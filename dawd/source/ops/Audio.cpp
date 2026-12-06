#include "Ops.h"
#include "../EngineHelpers.h"

#include <array>

// Audio settings (audioSettings): rate and bit depth of new recordings
// belong to the song (tree.json) — all takes of a song have the same rate;
// the buffer size belongs to the device or live operation (audio.json in the
// --config folder). Under JACK (UNIDAW_AUDIO=jack, pipewire-jack) the
// PipeWire graph decides rate and block: dawd changes it via pw-metadata
// clock.force-rate / clock.force-quantum (applies to the whole computer
// while dawd runs) and reopens the device — JUCE's JACK device reads
// rate and block only on opening. Under ALSA (PipeWire ALSA plugin, test
// suite) dawd changes only its own device setup, nothing global.
namespace dawd
{
    namespace
    {
        constexpr std::array<int, 5> sampleRates { 44100, 48000, 88200, 96000, 192000 };   // UC: 176.4 kHz broken
        constexpr std::array<int, 6> bufferSizes { 32, 64, 128, 256, 512, 1024 };
        constexpr std::array<int, 3> bitDepths { 16, 24, 32 };

        template <size_t N>
        bool allowed (const std::array<int, N>& a, int v)
        {
            return std::find (a.begin(), a.end(), v) != a.end();
        }

        template <size_t N>
        juce::var listVar (const std::array<int, N>& a)
        {
            juce::Array<juce::var> l;

            for (auto v : a)
                l.add (v);

            return l;
        }

        juce::AudioDeviceManager& adm (DawdContext& ctx)
        {
            return ctx.engine->getDeviceManager().deviceManager;
        }

        bool isJack (DawdContext& ctx)
        {
            return ctx.audioOpen && adm (ctx).getCurrentAudioDeviceType() == "JACK";
        }

        juce::File settingsFile (DawdContext& ctx)
        {
            return ctx.engine->getPropertyStorage().getAppPrefsFolder().getChildFile ("audio.json");
        }

        // pw-metadata -n settings 0 <key> <value>; value 0 releases the setting
        bool pwForce (const juce::String& key, int value)
        {
            juce::ChildProcess p;

            if (! p.start (juce::StringArray { "pw-metadata", "-n", "settings", "0", key, juce::String (value) }))
                return false;

            p.waitForProcessToFinish (3000);
            return p.getExitCode() == 0;
        }

        // Reopen the device until it reports the wanted rate/block size
        // (PipeWire switches the driver only after force-*); 0 = any
        void reopenJack (DawdContext& ctx, int rate, int block)
        {
            auto& m = adm (ctx);

            for (int i = 0; i < 30; ++i)
            {
                m.closeAudioDevice();

                if (i > 0)
                    juce::Thread::sleep (100);

                m.restartLastAudioDevice();
                auto* d = m.getCurrentAudioDevice();

                if (d == nullptr)
                    continue;

                if ((rate == 0 || (int) d->getCurrentSampleRate() == rate)
                    && (block == 0 || d->getCurrentBufferSizeSamples() == block))
                    return;
            }

            std::cerr << "[audio] JACK meldet nach dem Umstellen nicht " << rate << " Hz / " << block << " Frames\n";
        }

        // Bit depth of the recordings on all wave inputs (also after a
        // rebuild of the devices and before every recording)
        void applyBitDepth (DawdContext& ctx)
        {
            auto bits = ctx.tree ? ctx.tree->recordBitDepth : 24;

            for (auto* wi : ctx.engine->getDeviceManager().getWaveInputDevices())
                if (wi->getBitDepth() != bits)
                    wi->setBitDepth (bits);
        }

        // Apply the song's rate and buffer; "" = ok
        juce::String applyDevice (DawdContext& ctx)
        {
            if (! ctx.audioOpen)
                return {};

            auto rate = ctx.tree ? ctx.tree->sampleRate : 0;
            auto block = ctx.bufferSetting;

            if (isJack (ctx))
            {
                bool changed = false;

                if (rate != ctx.forcedRate)
                {
                    if (! pwForce ("clock.force-rate", rate))
                        return "pw-metadata failed (clock.force-rate)";

                    ctx.forcedRate = rate;
                    changed = true;
                }

                if (block != ctx.forcedQuantum)
                {
                    if (! pwForce ("clock.force-quantum", block))
                        return "pw-metadata failed (clock.force-quantum)";

                    ctx.forcedQuantum = block;
                    changed = true;
                }

                if (changed)
                    reopenJack (ctx, rate, block);
            }
            else if (adm (ctx).getCurrentAudioDevice() != nullptr)   // without device: only saved
            {
                auto& m = adm (ctx);
                auto setup = m.getAudioDeviceSetup();
                auto old = setup;

                // 0 = back to what the device had at start
                setup.sampleRate = rate > 0 ? rate : ctx.deviceRate;
                setup.bufferSize = block > 0 ? block : ctx.deviceBuffer;

                if (setup.sampleRate != old.sampleRate || setup.bufferSize != old.bufferSize)
                {
                    auto err = m.setAudioDeviceSetup (setup, true);

                    if (err.isNotEmpty())
                        return "audio device: " + err;
                }
            }

            applyBitDepth (ctx);
            return {};
        }

        juce::var info (DawdContext& ctx)
        {
            auto* d = ctx.audioOpen ? adm (ctx).getCurrentAudioDevice() : nullptr;
            auto rate = d ? d->getCurrentSampleRate() : 0.0;
            auto block = d ? d->getCurrentBufferSizeSamples() : 0;

            auto r = resultObj (true, {
                { "api", ! ctx.audioOpen ? "none" : isJack (ctx) ? "jack" : "alsa" },
                { "device", d ? d->getName() : juce::String() },
                { "sampleRate", rate },
                { "bufferSize", block },
                { "bufferMs", rate > 0 ? std::round (block * 10000.0 / rate) / 10.0 : 0.0 },
                { "bufferSetting", ctx.bufferSetting },
                { "bufferSizes", listVar (bufferSizes) },
                { "sampleRates", listVar (sampleRates) },
                { "bitDepths", listVar (bitDepths) } });

            auto* o = r.getDynamicObject();

            // Audio graph created? When idle, releaseIdleGraph frees it
            o->setProperty ("graphActive", ctx.edit != nullptr && ctx.edit->getTransport().isPlayContextActive());

            if (ctx.tree)
            {
                auto p = new juce::DynamicObject();
                p->setProperty ("sampleRate", ctx.tree->sampleRate);
                p->setProperty ("recordBitDepth", ctx.tree->recordBitDepth);
                o->setProperty ("project", juce::var (p));
            }

            return r;
        }

        juce::var fail (const juce::String& e) { return resultObj (false, { { "error", e } }); }
    }

    void audioStartup (DawdContext& ctx)
    {
        if (ctx.audioOpen)
        {
            auto setup = adm (ctx).getAudioDeviceSetup();
            ctx.deviceRate = setup.sampleRate;
            ctx.deviceBuffer = setup.bufferSize;
        }

        auto json = juce::JSON::parse (settingsFile (ctx));
        auto b = (int) json.getProperty ("bufferSize", 0);
        ctx.bufferSetting = allowed (bufferSizes, b) ? b : 0;
        ctx.midiChasePort = juce::JSON::parse (ctx.configDir.getChildFile ("midi-chase.json")).getProperty ("port", {}).toString();

        if (auto err = applyDevice (ctx); err.isNotEmpty())
            std::cerr << "[audio] " << err << "\n";
    }

    void audioProjectChanged (DawdContext& ctx)
    {
        if (auto err = applyDevice (ctx); err.isNotEmpty())
            std::cerr << "[audio] " << err << "\n";
    }

    void audioShutdown (DawdContext& ctx)
    {
        // Release only what dawd set itself
        if (ctx.forcedRate != 0)
            pwForce ("clock.force-rate", 0);

        if (ctx.forcedQuantum != 0)
            pwForce ("clock.force-quantum", 0);

        ctx.forcedRate = ctx.forcedQuantum = 0;
    }

    // audioSettings {bufferSize?, sampleRate?, recordBitDepth?} — without
    // parameters only read. sampleRate 0 = what the device has. Check
    // everything first, an error changes nothing.
    juce::var opAudioSettings (DawdContext& ctx, const juce::var& cmd)
    {
        auto has = [&cmd] (const char* k) { return cmd.hasProperty (k); };
        auto b = (int) cmd.getProperty ("bufferSize", ctx.bufferSetting);
        auto rate = (int) cmd.getProperty ("sampleRate", ctx.tree ? ctx.tree->sampleRate : 0);
        auto bits = (int) cmd.getProperty ("recordBitDepth", ctx.tree ? ctx.tree->recordBitDepth : 24);

        if (has ("bufferSize") && b != 0 && ! allowed (bufferSizes, b))
            return fail ("bufferSize must be 0 (default) or one of 32, 64, 128, 256, 512, 1024");

        if ((has ("sampleRate") || has ("recordBitDepth")) && ! ctx.tree)
            return fail ("no tree (sampleRate and recordBitDepth belong to the song)");

        if (has ("sampleRate") && rate != 0 && ! allowed (sampleRates, rate))
            return fail ("sampleRate must be 0 (device) or one of 44100, 48000, 88200, 96000, 192000");

        if (has ("recordBitDepth") && ! allowed (bitDepths, bits))
            return fail ("recordBitDepth must be 16, 24 or 32");

        if (has ("bufferSize") && b != ctx.bufferSetting)
        {
            auto o = new juce::DynamicObject();
            o->setProperty ("bufferSize", b);

            if (! settingsFile (ctx).replaceWithText (juce::JSON::toString (juce::var (o))))
                return fail ("cannot write " + settingsFile (ctx).getFullPathName());

            ctx.bufferSetting = b;
        }

        if (ctx.tree && (has ("sampleRate") || has ("recordBitDepth")))
        {
            ctx.tree->sampleRate = rate;
            ctx.tree->recordBitDepth = bits;

            if (! ctx.tree->save())
                return fail ("cannot write tree.json");
        }

        if (auto err = applyDevice (ctx); err.isNotEmpty())
            return fail (err);

        return info (ctx);
    }

    // MIDI sync out (midiSync {port?, mtc?, clock?}): MIDI Timecode and MIDI
    // Clock at one MIDI output — native in the engine (MidiOutputDevice:
    // sendTimecode/sendMidiClock, generators in the playback graph). Like
    // audioSettings a setting of this computer, not of the song: no node
    // action, no undo; the engine keeps the flags per port in Settings.xml
    // of the --config folder. One port at a time — setting a port moves
    // both flags there. MTC runs at the timecode rate of the edit (24 fps
    // by default), MIDI Clock follows the tempo track (24 per quarter, song
    // position pointer on start and jumps). A test instance only sees the
    // Midi Through loopback.
    namespace
    {
        juce::Array<te::MidiOutputDevice*> syncOutputs (DawdContext& ctx)
        {
            juce::Array<te::MidiOutputDevice*> out;
            auto& dm = ctx.engine->getDeviceManager();

            for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
                if (auto* d = dm.getMidiOutDevice (i))
                    if (! ctx.midiLoopbackOnly || isMidiLoopbackPort (d->getName()))
                        out.add (d);

            return out;
        }

        te::MidiOutputDevice* syncOutput (DawdContext& ctx, const juce::String& name)
        {
            for (auto* d : syncOutputs (ctx))
                if (d->getName() == name)
                    return d;

            return nullptr;
        }

        juce::var midiSyncInfo (DawdContext& ctx)
        {
            juce::Array<juce::var> ports;
            juce::String port;
            bool mtc = false, clock = false;

            for (auto* d : syncOutputs (ctx))
            {
                ports.add (d->getName());

                if (port.isEmpty() && (d->isSendingTimecode() || d->isSendingClock()))
                {
                    port = d->getName();
                    mtc = d->isSendingTimecode();
                    clock = d->isSendingClock();
                }
            }

            const int fps = ctx.edit != nullptr ? ctx.edit->getTimecodeFormat().getFPS() : 24;
            return resultObj (true, { { "port", port }, { "mtc", mtc }, { "clock", clock },
                                      { "mtcFps", fps }, { "ports", ports } });
        }
    }

    juce::var opMidiSync (DawdContext& ctx, const juce::var& cmd)
    {
        auto has = [&cmd] (const char* k) { return cmd.hasProperty (k); };
        auto& dm = ctx.engine->getDeviceManager();

        // The ALSA sequencer shows up in the device list only after a moment
        // (PipeWire): rescan with retries before reporting "no MIDI output"
        if (dm.getNumMidiOutDevices() == 0 && ctx.audioOpen)
        {
            for (int i = 0; i < 20 && dm.getNumMidiOutDevices() == 0; ++i)
            {
                dm.rescanMidiDeviceList();
                juce::Thread::sleep (100);
                juce::Timer::callPendingTimersSynchronously();
            }
        }

        if (! has ("port") && ! has ("mtc") && ! has ("clock"))
            return midiSyncInfo (ctx);

        auto cur = midiSyncInfo (ctx);
        auto portV = cmd.getProperty ("port", cur["port"]);
        auto mtcV = cmd.getProperty ("mtc", cur["mtc"]);
        auto clockV = cmd.getProperty ("clock", cur["clock"]);

        if (! portV.isString())
            return fail ("port must be the name of a MIDI output (midiSync without values lists them) or \"\" for off");

        if (! mtcV.isBool() || ! clockV.isBool())
            return fail ("mtc and clock must be true or false");

        auto port = portV.toString().trim();
        bool mtc = (bool) mtcV, clock = (bool) clockV;

        if (port.isEmpty())
        {
            if ((has ("mtc") && mtc) || (has ("clock") && clock))
                return fail ("no port: name the MIDI output for MTC and MIDI Clock (midiSync without values lists them)");

            mtc = clock = false;
        }
        else if (syncOutput (ctx, port) == nullptr)
        {
            juce::StringArray names;

            for (auto* d : syncOutputs (ctx))
                names.add (d->getName());

            return fail ("unknown MIDI output '" + port + "'"
                         + (names.isEmpty() ? juce::String (" (no MIDI output found)")
                                            : " (outputs: " + names.joinIntoString (", ") + ")"));
        }

        // MTC out into the port unidaw chases (Midi Through: out comes back
        // in) would make the transport follow its own timecode
        if (mtc && port.isNotEmpty() && port == ctx.midiChasePort)
            return fail ("'" + port + "' is the MTC chase input: MTC out on the same port would chase its own timecode (midiChase {port: \"\"} first)");

        // A port that sends must be open: enable it (the engine reopens the
        // device list and rebuilds the playback contexts)
        if (auto* d = syncOutput (ctx, port); d != nullptr && (mtc || clock) && ! d->isEnabled())
        {
            d->setEnabled (true);
            juce::Timer::callPendingTimersSynchronously();
        }

        for (auto* d : syncOutputs (ctx))
        {
            const bool target = d->getName() == port;

            if (d->isSendingTimecode() != (target && mtc))
                d->flipSendingTimecode();

            d->setSendingClock (target && clock);
        }

        // The playback graph builds the sync nodes only for ports that send
        if (ctx.edit != nullptr)
            ctx.edit->restartPlayback();

        return midiSyncInfo (ctx);
    }

    // MTC chase (midiChase {port?}): the transport follows incoming MIDI
    // Timecode at one MIDI input — engine native (MidiTimecodeReader of the
    // input instance: full frame = stop and locate, quarter frames = play
    // and follow, start over when drift > 2 s, speed compensation for small
    // drift, stop 100 ms after the last quarter frame). The engine keeps the
    // source in the edit; unidaw keeps it as a setting of this computer
    // (midi-chase.json in --config, like midiSync) and puts it into every
    // edit it loads (midiChaseApply): no node action, no undo. While chasing,
    // the playback graph stays (the reader lives in its input instance).
    // A port that is not there (yet) stays set and chases once it shows up.
    namespace
    {
        juce::File chaseFile (DawdContext& ctx) { return ctx.configDir.getChildFile ("midi-chase.json"); }

        std::vector<std::shared_ptr<te::MidiInputDevice>> chaseInputs (DawdContext& ctx)
        {
            std::vector<std::shared_ptr<te::MidiInputDevice>> out;

            for (auto mi : ctx.engine->getDeviceManager().getMidiInDevices())
                if (dynamic_cast<te::PhysicalMidiInputDevice*> (mi.get()) != nullptr && inputAllowed (ctx, *mi))
                    out.push_back (mi);

            return out;
        }

        std::shared_ptr<te::MidiInputDevice> chaseInput (DawdContext& ctx, const juce::String& name)
        {
            if (name.isNotEmpty())
                for (auto mi : chaseInputs (ctx))
                    if (mi->getName() == name)
                        return mi;

            return {};
        }

        juce::var midiChaseInfo (DawdContext& ctx)
        {
            juce::Array<juce::var> ports;

            for (auto mi : chaseInputs (ctx))
                ports.add (mi->getName());

            const bool found = chaseInput (ctx, ctx.midiChasePort) != nullptr;
            const bool chasing = found && ctx.edit != nullptr && ctx.edit->isTimecodeSyncEnabled();
            auto test = new juce::DynamicObject();
            test->setProperty ("running", ctx.mtcTestSource != nullptr && ctx.mtcTestSource->isThreadRunning());
            test->setProperty ("start", ctx.mtcTestStart);
            test->setProperty ("seconds", ctx.mtcTestSeconds);
            return resultObj (true, { { "port", ctx.midiChasePort }, { "found", found }, { "chasing", chasing },
                                      { "ports", ports }, { "test", juce::var (test) } });
        }

        // Built-in MTC source (midiChase {test}): plays the video player for
        // trying chase without a device. Sends like tools/mtc_send.py to the
        // Midi Through loopback — a full frame at start (locate), 200 ms
        // later quarter frames in real time for `seconds` (play), then
        // nothing (the chasing transport stops 100 ms later). 24 fps. Own
        // ALSA output on its own thread: the engine's devices stay untouched.
        struct MtcTestSource : juce::Thread
        {
            MtcTestSource (std::unique_ptr<juce::MidiOutput> o, double s, double len)
                : juce::Thread ("unidaw MTC test source"), out (std::move (o)), start (s), seconds (len) {}

            ~MtcTestSource() override { stopThread (2000); }

            void run() override
            {
                constexpr int fps = 24;   // MTC rate code 0
                auto split = [] (int frame, int& h, int& m, int& s, int& f)
                {
                    f = frame % fps;
                    const int sec = frame / fps;
                    h = sec / 3600 % 24; m = sec / 60 % 60; s = sec % 60;
                };
                // wait until t (ms, hi-res clock); false when asked to stop
                auto waitUntil = [this] (double t)
                {
                    for (;;)
                    {
                        if (threadShouldExit())
                            return false;

                        const double left = t - juce::Time::getMillisecondCounterHiRes();

                        if (left <= 0)
                            return true;

                        if (left > 2)
                            wait (juce::jmin (50, (int) left - 1));
                    }
                };

                int frame0 = juce::roundToInt (start * fps);
                int h, m, s, f;
                split (frame0, h, m, s, f);
                const juce::uint8 full[] = { 0xF0, 0x7F, 0x7F, 0x01, 0x01, (juce::uint8) h, (juce::uint8) m,
                                             (juce::uint8) s, (juce::uint8) f, 0xF7 };
                out->sendMessageNow (juce::MidiMessage (full, (int) sizeof (full)));

                double t0 = juce::Time::getMillisecondCounterHiRes() + 200.0;   // the chasing side locates first
                const double step = 1000.0 / (4 * fps);
                frame0 -= frame0 % 2;   // piece 0 on even frames

                for (int n = 0; n * step < seconds * 1000.0; ++n)
                {
                    if (! waitUntil (t0 + n * step))
                        return;

                    const int piece = n % 8;
                    split (frame0 + (n - piece) / 4, h, m, s, f);
                    const int nibble = std::array<int, 8> { f & 15, f >> 4, s & 15, s >> 4, m & 15, m >> 4, h & 15, h >> 4 }[(size_t) piece];
                    out->sendMessageNow (juce::MidiMessage::quarterFrame (piece, nibble));
                }
            }

            std::unique_ptr<juce::MidiOutput> out;
            double start, seconds;
        };

        void stopMtcTest (DawdContext& ctx)
        {
            ctx.mtcTestSource.reset();   // the destructor stops the thread
        }
    }

    void midiChaseApply (DawdContext& ctx)
    {
        if (ctx.edit == nullptr)
            return;

        auto& edit = *ctx.edit;
        auto dev = chaseInput (ctx, ctx.midiChasePort);

        if (dev == nullptr)
        {
            if (edit.isTimecodeSyncEnabled())
                edit.enableTimecodeSync (false);

            return;
        }

        if (! dev->isEnabled())
        {
            dev->setEnabled (true);
            ctx.engine->getDeviceManager().dispatchPendingUpdates();
        }

        if (! edit.isTimecodeSyncEnabled() || edit.getCurrentMidiTimecodeSource() != dev)
        {
            edit.setCurrentMidiTimecodeSource (dev);
            edit.enableTimecodeSync (true);
        }

        edit.getTransport().ensureContextAllocated();
    }

    juce::var opMidiChase (DawdContext& ctx, const juce::var& cmd)
    {
        auto& dm = ctx.engine->getDeviceManager();

        // The ALSA sequencer shows up only after a moment (as in midiSync)
        if (dm.getNumMidiInDevices() == 0 && ctx.audioOpen)
        {
            for (int i = 0; i < 20 && dm.getNumMidiInDevices() == 0; ++i)
            {
                dm.rescanMidiDeviceList();
                juce::Thread::sleep (100);
                juce::Timer::callPendingTimersSynchronously();
            }
        }

        const bool hasPort = cmd.hasProperty ("port"), hasTest = cmd.hasProperty ("test");

        if (! hasPort && ! hasTest)
            return midiChaseInfo (ctx);

        auto port = ctx.midiChasePort;

        if (hasPort)
        {
            auto portV = cmd.getProperty ("port", {});

            if (! portV.isString())
                return fail ("port must be the name of a MIDI input (midiChase without values lists them) or \"\" for off");

            port = portV.toString().trim();

            if (port.isNotEmpty() && chaseInput (ctx, port) == nullptr)
            {
                juce::StringArray names;

                for (auto mi : chaseInputs (ctx))
                    names.add (mi->getName());

                return fail ("unknown MIDI input '" + port + "'"
                             + (names.isEmpty() ? juce::String (" (no MIDI input found)")
                                                : " (inputs: " + names.joinIntoString (", ") + ")"));
            }

            // Midi Through: what unidaw sends as MTC comes back in
            if (port.isNotEmpty())
                for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
                    if (auto* d = dm.getMidiOutDevice (i); d != nullptr && d->getName() == port && d->isSendingTimecode())
                        return fail ("'" + port + "' sends unidaw's MTC (midiSync): chasing it would follow its own timecode (midiSync {port: \"\"} first)");
        }

        // Built-in test source (test {start, seconds} | false): checked in full
        // before anything changes
        std::unique_ptr<juce::MidiOutput> testOut;
        double testStart = 0, testSeconds = 8;
        const auto testV = cmd.getProperty ("test", {});
        const bool testStop = hasTest && testV.isBool() && ! (bool) testV;

        if (hasTest && ! testStop)
        {
            const auto* o = testV.getDynamicObject();
            const auto startV = o != nullptr ? o->getProperty ("start") : juce::var();
            const auto secondsV = o != nullptr ? o->getProperty ("seconds") : juce::var();

            if (o == nullptr || (! startV.isVoid() && ! (startV.isInt() || startV.isInt64() || startV.isDouble()))
                || (! secondsV.isVoid() && ! (secondsV.isInt() || secondsV.isInt64() || secondsV.isDouble())))
                return fail ("test must be {start, seconds} (numbers in seconds) or false to stop the test source");

            testStart = startV.isVoid() ? 0.0 : (double) startV;
            testSeconds = secondsV.isVoid() ? 8.0 : (double) secondsV;

            if (testStart < 0 || testStart >= 86400)
                return fail ("test.start must be 0 to 86399 seconds");

            if (testSeconds <= 0 || testSeconds > 600)
                return fail ("test.seconds must be more than 0 and at most 600");

            // The source sends to Midi Through: only that loopback brings it back in
            if (! port.startsWith ("Midi Through") || chaseInput (ctx, port) == nullptr)
                return fail ("the MTC test source sends to Midi Through: choose a Midi Through port as Chase MTC first"
                             " (midiChase {port: \"Midi Through Port-0\"})");

            for (auto& info : juce::MidiOutput::getAvailableDevices())
                if (info.name == port)
                    testOut = juce::MidiOutput::openDevice (info.identifier);

            if (testOut == nullptr)
                return fail ("cannot open the MIDI output '" + port + "' for the MTC test source");
        }

        if (hasPort && port != ctx.midiChasePort)
        {
            auto o = new juce::DynamicObject();
            o->setProperty ("port", port);

            if (! chaseFile (ctx).replaceWithText (juce::JSON::toString (juce::var (o))))
                return fail ("cannot write " + chaseFile (ctx).getFullPathName());

            ctx.midiChasePort = port;
            stopMtcTest (ctx);   // it fed the old port
        }

        if (testStop)
            stopMtcTest (ctx);

        if (testOut != nullptr)
        {
            stopMtcTest (ctx);
            ctx.mtcTestStart = testStart;
            ctx.mtcTestSeconds = testSeconds;
            ctx.mtcTestSource = std::make_shared<MtcTestSource> (std::move (testOut), testStart, testSeconds);
            ctx.mtcTestSource->startThread();
        }

        midiChaseApply (ctx);
        return midiChaseInfo (ctx);
    }
}
