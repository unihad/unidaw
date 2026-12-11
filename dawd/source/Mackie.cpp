#include "Mackie.h"
#include "OpRegistry.h"
#include "EngineHelpers.h"
#include "Routing.h"
#include "Automation.h"

#include <cmath>
#include <deque>
#include <map>

// Mackie Control (Mackie.h). The protocol lives in the engine profile
// te::MackieMCU (tracktion_MackieMCU.cpp): it decodes the device and drives
// its motors, LEDs and display. unidaw derives from it and takes over the
// incoming messages that would change the song (acceptMidiMessageInt is the
// one virtual entry): those become ops. The outgoing fader and pan values come
// from the fader unidaw sets (faderTrackOf — for a MIDI track behind its
// instrument), not from the volume plugin of the track the engine would read.
// MIDI numbers (from the engine profile): fader = pitch bend on channels
// 1..8 (9 = master), V-Pot = CC 0x10..0x17 relative (bit 6 = left, bits 0..3
// = steps), notes: solo 0x08..0x0f, mute 0x10..0x17, fader touch 0x68..0x6f
// (0x70 = master), bank 0x2e/0x2f, channel 0x30/0x31, stop 0x5d, play 0x5e,
// record 0x5f. Extenders (te::MackieXT, up to 3) have their own MIDI port and
// the same channel messages without master and transport; the engine hands
// them to the MCU with their device index (1..3) — channel = 8 * device +
// strip. The master fader sets the volume of Main (op mainMix).
namespace dawd
{
    namespace
    {
        constexpr int tickMs = 60;           // like Push 2, OSC and the UI faders
        constexpr juce::uint32 echoMs = 1500; // an echo on the loopback comes back within this
        constexpr juce::uint32 echoKeepMs = 30000; // a busy message thread handles it much later

        juce::var object (std::initializer_list<std::pair<const char*, juce::var>> props)
        {
            auto o = new juce::DynamicObject();

            for (auto& [k, v] : props)
                o->setProperty (k, v);

            return juce::var (o);
        }

        juce::var fail (const juce::String& e) { return resultObj (false, { { "error", e } }); }

        // Track of a channel strip: user tracks without lanes (modules,
        // freeze tracks and take lanes are no channel of their own)
        bool isChannelTrack (const te::Track& t)
        {
            auto* at = dynamic_cast<const te::AudioTrack*> (&t);
            return at != nullptr && ! isRoutingTrack (*at) && laneGroupOf (*at) == nullptr;
        }

        struct UnidawMcu;

        constexpr int maxExtenders = te::MackieMCU::maxNumSurfaces - 1;

        struct MackieState
        {
            DawdContext* ctx = nullptr;
            UnidawMcu* surface = nullptr;
            te::ExternalController* controller = nullptr;
            std::vector<te::ExternalController*> extenders;   // XT 1..3 = device index 1..3
        };

        MackieState& state()
        {
            static MackieState s;
            return s;
        }

        //======================================================================
        struct UnidawMcu : public te::MackieMCU
        {
            UnidawMcu (te::ExternalControllerManager& ecm, DawdContext& c) : te::MackieMCU (ecm), ctx (c)
            {
                ledSent.fill (-1);
                ticker.owner = this;
                ticker.startTimer (tickMs);
            }

            ~UnidawMcu() override
            {
                ticker.stopTimer();

                if (state().surface == this)
                    state().surface = nullptr;
            }

            DawdContext& ctx;

            // Counters (message thread)
            int received = 0, ran = 0, failed = 0, ignored = 0, echoes = 0;
            juce::var last;

            //==================================================================
            // Incoming (message thread: ExternalController::handleAsyncUpdate)
            void acceptMidiMessageInt (int deviceIndex, const juce::MidiMessage& m) override
            {
                ++received;

                if (isEcho (deviceIndex, m))
                {
                    ++echoes;
                    return;
                }

                syncEdit();

                const auto* d = m.getRawData();
                const int size = m.getRawDataSize();

                if (size < 1)
                    return;

                const int status = d[0];

                // Fader of a channel (pitch bend, 14 bit, top = 0x3f70 like the engine)
                if (status >= 0xe0 && status <= 0xe7 && size >= 3)
                {
                    const float pos = juce::jlimit (0.0f, 1.0f, (float) ((d[2] << 7) + d[1]) / (float) 0x3f70);
                    fader ((status & 0x0f) + 8 * deviceIndex, pos);
                    return;
                }

                // Master fader (MCU only): volume of Main
                if (status == 0xe8 && size >= 3 && deviceIndex == deviceIdx)
                {
                    master (juce::jlimit (0.0f, 1.0f, (float) ((d[2] << 7) + d[1]) / (float) 0x3f70));
                    return;
                }

                // V-Pot = pan, 0.02 per step like the engine
                if (status == 0xb0 && size >= 3 && d[1] >= 0x10 && d[1] <= 0x17)
                {
                    const int steps = (d[2] & 0x0f) * ((d[2] & 0x40) != 0 ? -1 : 1);
                    vpot ((d[1] & 0x0f) + 8 * deviceIndex, steps);
                    return;
                }

                if (status == 0x90 && size >= 3)
                {
                    // An MCU button sends 0x7f pressed, 0 released. Low values are
                    // no press: a note on with velocity 0 (an LED off) comes back
                    // through the ALSA/UMP path as velocity 1 on the loopback
                    const int n = d[1];
                    const bool down = d[2] >= 0x40;

                    // Fader touch: letting go ends the gesture (one undo step per gesture)
                    if (n >= 0x68 && n <= 0x6f)
                    {
                        if (! down)
                            ++gesture[(size_t) juce::jlimit (0, maxNumChannels - 1, (n - 0x68) + 8 * deviceIndex)];

                        return;
                    }

                    if (n == 0x70 && deviceIndex == deviceIdx)
                    {
                        if (! down)
                            ++gesture[masterGesture];

                        return;
                    }

                    // Banks: the engine moves channelStart and refreshes the device
                    if (n >= 0x2e && n <= 0x31)
                    {
                        te::MackieMCU::acceptMidiMessageInt (deviceIndex, m);
                        return;
                    }

                    if (! down)
                        return;   // button released

                    if (n >= 0x08 && n <= 0x0f)  { button ("solo", (n - 0x08) + 8 * deviceIndex); return; }
                    if (n >= 0x10 && n <= 0x17)  { button ("mute", (n - 0x10) + 8 * deviceIndex); return; }
                    if (n == 0x5d)               { button ("stop", -1); return; }
                    if (n == 0x5e)               { button ("play", -1); return; }
                    if (n == 0x5f)               { button ("record", -1); return; }

                    ++ignored;
                    return;
                }

                // Device ready (MCU 0x14, XT 0x15): the engine initialises the device again
                if (status == 0xf0 && size >= 6 && d[1] == 0 && d[2] == 0 && d[3] == 0x66 && (d[4] == 0x14 || d[4] == 0x15) && d[5] == 0x01)
                {
                    te::MackieMCU::acceptMidiMessageInt (deviceIndex, m);
                    return;
                }

                // Everything else (automation, editing, zoom,
                // markers, plugin and send modes, flip): not mapped — the
                // engine would change the edit past the op registry
                ++ignored;
            }

            //==================================================================
            // Outgoing: values of the fader unidaw sets
            void moveFader (int channel, float enginePos) override
            {
                float pos = enginePos;

                if (auto* vol = channelFader (channel))
                    pos = te::decibelsToVolumeFaderPosition ((float) faderSetDb (*vol));

                const int dev = channel / 8, ch = channel % 8;
                const auto before = lastFaderPos[dev][ch];
                te::MackieMCU::moveFader (channel, pos);

                if (lastFaderPos[dev][ch] != before && ! flipped)
                {
                    const int v = (int) lastFaderPos[dev][ch];
                    expectEcho (dev, { (juce::uint8) (0xe0 + ch), (juce::uint8) (v & 0x7f), (juce::uint8) (v >> 7) });
                }
            }

            // Master fader: the volume of Main, not the engine's master volume
            // (unidaw keeps that at 0 dB)
            te::VolumeAndPanPlugin* mainVolume() const
            {
                if (ctx.edit == nullptr || ! externalControllerManager.isAttachedToEdit (ctx.edit.get()))
                    return nullptr;

                auto* m = mainBusTrack (*ctx.edit);
                return m != nullptr ? m->getVolumePlugin() : nullptr;
            }

            void moveMasterLevelFader (float enginePos) override
            {
                auto* vol = mainVolume();

                if (vol == nullptr)
                    return;

                juce::ignoreUnused (enginePos);
                const auto before = lastFaderPos[deviceIdx][8];
                te::MackieMCU::moveMasterLevelFader (te::decibelsToVolumeFaderPosition ((float) faderSetDb (*vol)));

                if (lastFaderPos[deviceIdx][8] != before)
                {
                    const int v = (int) lastFaderPos[deviceIdx][8];
                    expectEcho (deviceIdx, { 0xe8, (juce::uint8) (v & 0x7f), (juce::uint8) (v >> 7) });
                }
            }

            void movePanPot (int channel, float enginePan) override
            {
                float pan = enginePan;

                if (auto* vol = channelFader (channel))
                    pan = (float) faderSetPan (*vol);

                if (juce::isPositiveAndBelow (channel, maxNumChannels))
                    panSent[(size_t) channel] = pan;

                te::MackieMCU::movePanPot (channel, pan);
            }

            // Mute/solo LEDs only on a change: the engine sends all of them again
            // on every transport update (every 250 ms while playing) — on the
            // loopback each lit LED would swallow the next press as its echo
            std::array<int, maxNumChannels> ledSent {};

            void initialiseDevice (bool connect) override
            {
                ledSent.fill (-1);
                te::MackieMCU::initialiseDevice (connect);
            }

            void updateSoloAndMute (int channel, te::Track::MuteAndSoloLightState s, bool isBright) override
            {
                const bool solo = (s & te::Track::soloLit) != 0 || (isBright && (s & te::Track::soloFlashing) != 0);
                const bool mute = (s & te::Track::muteLit) != 0 || (isBright && (s & te::Track::muteFlashing) != 0);
                const int leds = (solo ? 1 : 0) | (mute ? 2 : 0);

                if (juce::isPositiveAndBelow (channel, maxNumChannels))
                {
                    if (ledSent[(size_t) channel] == leds)
                        return;

                    ledSent[(size_t) channel] = leds;
                }

                expectEcho (channel / 8, { 0x90, (juce::uint8) (0x08 + channel % 8), (juce::uint8) (solo ? 0x7f : 0) });
                expectEcho (channel / 8, { 0x90, (juce::uint8) (0x10 + channel % 8), (juce::uint8) (mute ? 0x7f : 0) });
                te::MackieMCU::updateSoloAndMute (channel, s, isBright);
            }

            void playStateChanged (bool isPlaying) override
            {
                expectEcho (deviceIdx, { 0x90, 0x5e, (juce::uint8) (isPlaying ? 0x7f : 0) });
                expectEcho (deviceIdx, { 0x90, 0x5d, (juce::uint8) (isPlaying ? 0 : 0x7f) });
                te::MackieMCU::playStateChanged (isPlaying);
            }

            void recordStateChanged (bool isRecording) override
            {
                expectEcho (deviceIdx, { 0x90, 0x5f, (juce::uint8) (isRecording ? 0x7f : 0) });

                if (isRecording)
                    expectEcho (deviceIdx, { 0x90, 0x5d, 0 });

                te::MackieMCU::recordStateChanged (isRecording);
            }

            //==================================================================
            // Echo filter: on the Midi Through loopback (test instance) the
            // output comes back as input — without it a lit Play LED would
            // press Play again, a sent fader position would set the volume.
            // Only when input and output of that device (MCU or XT) are the
            // same loopback port; a real device never echoes. A press equal to
            // a message sent to the same device less than 1.5 s before it
            // arrived counts as its echo. Arrival = time stamp of the MIDI
            // input thread, not the time the message thread handles it: under
            // load the message thread can be busy for longer than 1.5 s (graph
            // build at play) — the echo of the Play LED would press Play again.
            struct Echo { int dev; std::array<juce::uint8, 3> bytes; juce::uint32 time; };
            std::deque<Echo> echoQueue;

            // Controller (ports) of a device index: the MCU or one of its extenders
            te::ExternalController* deviceController (int dev) const
            {
                if (dev == deviceIdx)
                    return owner;

                for (auto* xt : extenders)
                    if (xt->getDeviceIndex() == dev)
                        return xt->owner;

                return nullptr;
            }

            bool echoFilterOn (int dev) const
            {
                auto* ec = deviceController (dev);

                if (ec == nullptr)
                    return false;

                auto in = ec->getMidiInputDevice (0);
                return in.isNotEmpty() && isMidiLoopbackPort (in) && in == ec->getBackChannelDevice (0);
            }

            void expectEcho (int dev, std::array<juce::uint8, 3> bytes)
            {
                if (! echoFilterOn (dev))
                    return;

                const auto now = juce::Time::getMillisecondCounter();

                // Kept longer than echoMs: its echo may wait in the queue of a busy message thread
                while (! echoQueue.empty() && now - echoQueue.front().time > echoKeepMs)
                    echoQueue.pop_front();

                echoQueue.push_back ({ dev, bytes, now });
            }

            // Arrival of a message in ms of getMillisecondCounter (the time
            // stamp JUCE gives on the MIDI input thread, in seconds)
            static juce::uint32 arrivalMs (const juce::MidiMessage& m)
            {
                const auto t = m.getTimeStamp();
                return t > 0.0 ? (juce::uint32) std::llround (t * 1000.0) : juce::Time::getMillisecondCounter();
            }

            bool isEcho (int dev, const juce::MidiMessage& m)
            {
                if (echoQueue.empty() || m.getRawDataSize() != 3)
                    return false;

                const auto* d = m.getRawData();
                const auto arrived = arrivalMs (m);

                // Not consumed: the loopback can bring a message back more than
                // once (another program on the port that passes MIDI through),
                // and one lost match would press a button. Age from send to
                // arrival; a few ms below zero = rounding of the two clocks
                for (auto& e : echoQueue)
                    if (const auto age = (int) (arrived - e.time); age >= -10 && age <= (int) echoMs
                        && e.dev == dev && e.bytes[0] == d[0] && e.bytes[1] == d[1]
                        && (e.bytes[2] == d[2] || (d[0] == 0x90 && e.bytes[2] == 0 && d[2] <= 1)))
                        return true;

                return false;
            }

            //==================================================================
            // Channels
            te::AudioTrack* channelTrack (int channel) const
            {
                if (owner == nullptr)
                    return nullptr;

                return dynamic_cast<te::AudioTrack*> (externalControllerManager.getChannelTrack (getFaderBankOffset() + channel));
            }

            int bank() const { return owner != nullptr ? getFaderBankOffset() : 0; }

            te::VolumeAndPanPlugin* channelFader (int channel) const
            {
                if (ctx.edit == nullptr || ! externalControllerManager.isAttachedToEdit (ctx.edit.get()))
                    return nullptr;

                if (auto* t = channelTrack (channel))
                    if (auto* ft = faderTrackOf (*ctx.edit, *t))
                        return ft->getVolumePlugin();

                return nullptr;
            }

            // The engine follows ctx.edit (node switch, undo, other project)
            void syncEdit()
            {
                auto& ecm = externalControllerManager;

                if (! ecm.isAttachedToEdit (ctx.edit.get()))
                {
                    ecm.setCurrentEdit (ctx.edit.get(), nullptr);
                    trackNames.clear();
                    panSent.fill (-10.0f);
                }

                // The engine hands the edit to its controllers only when it
                // changes: one created after that still has none
                if (owner != nullptr && getEdit() != ctx.edit.get())
                {
                    owner->currentEditChanged (ctx.edit.get());
                    trackNames.clear();
                }
            }

            //==================================================================
            // Ops: queued, run in order on the next tick — not in the middle
            // of an op with a nested message loop
            struct Pending { juce::String op; juce::var cmd; juce::String key; };
            std::vector<Pending> queue;
            static constexpr size_t masterGesture = maxNumChannels;
            std::array<int, maxNumChannels + 1> gesture {};
            std::map<juce::String, double> panValue;     // pan of the running V-Pot gesture
            juce::uint32 lastTurn = 0;

            void note (const juce::String& what, const juce::String& err)
            {
                ++failed;
                last = object ({ { "control", what }, { "ok", false }, { "error", err } });
            }

            void enqueue (const juce::String& op, const juce::var& cmd, const juce::String& key = {})
            {
                // A fader sends many values per second: keep the newest per gesture
                if (key.isNotEmpty())
                    for (auto& p : queue)
                        if (p.key == key)
                        {
                            p.cmd = cmd;
                            return;
                        }

                queue.push_back ({ op, cmd, key });
            }

            void fader (int channel, float pos)
            {
                auto* t = channelTrack (channel);

                if (t == nullptr)
                {
                    note ("fader " + juce::String (channel + 1), "no track on this channel");
                    return;
                }

                const double db = juce::jlimit (-100.0, 6.0, (double) te::volumeFaderPositionToDB (pos));
                const auto key = t->getName() + ":volume:" + juce::String (gesture[(size_t) juce::jlimit (0, maxNumChannels - 1, channel)]);
                enqueue ("trackMix", object ({ { "track", t->getName() }, { "volumeDb", std::round (db * 100.0) / 100.0 } }), key);
            }

            void master (float pos)
            {
                if (mainVolume() == nullptr)
                {
                    note ("master fader", ctx.edit == nullptr ? "no edit" : "no Main");
                    return;
                }

                const double db = juce::jlimit (-100.0, 6.0, (double) te::volumeFaderPositionToDB (pos));
                enqueue ("mainMix", object ({ { "volumeDb", std::round (db * 100.0) / 100.0 } }),
                         "main:volume:" + juce::String (gesture[masterGesture]));
            }

            void vpot (int channel, int steps)
            {
                auto* t = channelTrack (channel);

                if (t == nullptr || steps == 0)
                {
                    if (t == nullptr)
                        note ("V-Pot " + juce::String (channel + 1), "no track on this channel");

                    return;
                }

                // A pause of 1 s ends the gesture: read the value anew
                const auto now = juce::Time::getMillisecondCounter();

                if (now - lastTurn > 1000)
                    panValue.clear();

                lastTurn = now;
                const auto key = t->getName() + ":pan";

                if (panValue.find (key) == panValue.end())
                {
                    auto* vol = channelFader (channel);
                    panValue[key] = vol != nullptr ? faderSetPan (*vol) : 0.0;
                }

                auto& x = panValue[key];
                x = juce::jlimit (-1.0, 1.0, x + steps * 0.02);
                enqueue ("trackMix", object ({ { "track", t->getName() }, { "pan", std::round (x * 1000.0) / 1000.0 } }), key);
            }

            void button (const juce::String& what, int channel)
            {
                if (ctx.edit == nullptr)
                {
                    note (what, "no edit");
                    return;
                }

                if (what == "solo" || what == "mute")
                {
                    auto* t = channelTrack (channel);

                    if (t == nullptr)
                    {
                        note (what + " " + juce::String (channel + 1), "no track on this channel");
                        return;
                    }

                    // Toggle on the state when the op runs (two presses in one tick = on and off)
                    auto o = new juce::DynamicObject();
                    o->setProperty ("track", t->getName());
                    o->setProperty (juce::Identifier (what), juce::var());
                    queue.push_back ({ "trackMix", juce::var (o), {} });
                    return;
                }

                queue.push_back ({ what, object ({}), {} });
            }

            // Section under the playhead, otherwise the first one
            juce::String sectionAtPlayhead()
            {
                auto sections = sortedSections (*ctx.edit);
                const double t = ctx.edit->getTransport().getPosition().inSeconds();

                for (auto* s : sections)
                    if (t >= s->getPosition().getStart().inSeconds() && t < s->getPosition().getEnd().inSeconds())
                        return s->getName();

                return sections.empty() ? juce::String() : sections.front()->getName();
            }

            void flush()
            {
                if (queue.empty() || (bool) ctx.load.snapshot().getProperty ("busy", false))
                    return;

                auto items = std::move (queue);
                queue.clear();

                for (auto& p : items)
                {
                    if (ctx.edit == nullptr)
                    {
                        note (p.op, "no edit");
                        continue;
                    }

                    auto& tc = ctx.edit->getTransport();
                    auto op = p.op;
                    auto cmd = p.cmd;

                    if (op == "trackMix" && (cmd.hasProperty ("solo") || cmd.hasProperty ("mute")))
                    {
                        const auto ref = cmd.getProperty ("track", {}).toString();
                        const auto i = trackIndexFor (*ctx.edit, ref);

                        if (i < 0)
                        {
                            note ("trackMix", "no such track: " + ref);
                            continue;
                        }

                        auto* t = userTracks (*ctx.edit)[i];

                        if (cmd.hasProperty ("solo"))
                            cmd.getDynamicObject()->setProperty ("solo", ! t->isSolo (false));
                        else
                            cmd.getDynamicObject()->setProperty ("mute", ! t->isMuted (false));
                    }
                    else if (op == "play")
                    {
                        if (tc.isRecording())
                            op = "record", cmd = object ({ { "on", false } });
                        else
                            cmd = object ({ { "on", ! tc.isPlaying() } });
                    }
                    else if (op == "stop")
                    {
                        if (tc.isRecording())
                            op = "record", cmd = object ({ { "on", false } });
                        else
                            op = "play", cmd = object ({ { "on", false } });
                    }
                    else if (op == "record")
                    {
                        if (tc.isRecording())
                            cmd = object ({ { "on", false } });
                        else
                            cmd = object ({ { "on", true }, { "section", sectionAtPlayhead() } });
                    }

                    run (op, cmd, p.key);
                }
            }

            void run (const juce::String& op, const juce::var& cmd, const juce::String& gestureKey)
            {
                // Origin in the event log; one fader gesture = one undo step
                cmd.getDynamicObject()->setProperty ("mcu", gestureKey.isNotEmpty() ? "mcu:" + gestureKey : juce::String ("button"));
                auto r = executeOp (ctx, op, cmd);   // across an auto-branch a fader plays on (executeOp)
                ++ran;
                const bool ok = (bool) r.getProperty ("ok", false);
                auto l = new juce::DynamicObject();
                l->setProperty ("op", op);
                l->setProperty ("ok", ok);

                if (! ok)
                {
                    ++failed;
                    l->setProperty ("error", r.getProperty ("error", {}));
                    std::cerr << "[mackie] " << op << ": " << r.getProperty ("error", {}).toString() << "\n";
                }

                last = juce::var (l);
            }

            //==================================================================
            // Every 60 ms: queued ops, the edit, fader and pan values and the
            // track names on the device (the engine only watches the volume
            // plugin of the track itself)
            std::array<float, maxNumChannels> panSent {};
            juce::StringArray trackNames;

            void tick()
            {
                if (owner == nullptr)
                    return;

                syncEdit();
                flush();
                syncEdit();   // an op may have loaded another edit (auto-branch)

                // An extender alone (MCU without input) still gets its faders and LEDs
                bool on = owner->isEnabled();

                for (auto* xt : extenders)
                    on = on || (xt->owner != nullptr && xt->owner->isEnabled());

                if (! on || ctx.edit == nullptr)
                    return;

                juce::StringArray names;

                for (int i = 0; i < numberOfFaderChannels; ++i)
                    names.add (channelTrack (i) != nullptr ? channelTrack (i)->getName() : juce::String());

                if (names != trackNames)
                {
                    trackNames = names;
                    owner->updateDeviceState();   // names, faders, pans, mute/solo of the bank
                }

                for (int i = 0; i < numberOfFaderChannels; ++i)
                    if (auto* vol = channelFader (i))
                    {
                        moveFader (i, 0.0f);   // sends only on a change (engine)

                        if (std::abs (faderSetPan (*vol) - panSent[(size_t) i]) > 0.001)
                            movePanPot (i, 0.0f);
                    }

                moveMasterLevelFader (0.0f);   // sends only on a change (engine)
            }

            struct Ticker : public juce::Timer
            {
                UnidawMcu* owner = nullptr;
                void timerCallback() override { owner->tick(); }
            };

            Ticker ticker;

            //==================================================================
            juce::var channels()
            {
                juce::Array<juce::var> out;

                for (int i = 0; i < numberOfFaderChannels; ++i)
                {
                    auto* t = ctx.edit != nullptr ? channelTrack (i) : nullptr;
                    auto* vol = t != nullptr ? channelFader (i) : nullptr;
                    const auto sent = (int) lastFaderPos[i / 8][i % 8];
                    auto o = object ({ { "channel", i + 1 }, { "track", t != nullptr ? juce::var (t->getName()) : juce::var() },
                                       { "faderOut", sent == 0x7fffffff ? juce::var() : juce::var (sent) } });

                    if (vol != nullptr)
                    {
                        o.getDynamicObject()->setProperty ("volumeDb", std::round (faderSetDb (*vol) * 100.0) / 100.0);
                        o.getDynamicObject()->setProperty ("pan", std::round (faderSetPan (*vol) * 1000.0) / 1000.0);
                    }

                    out.add (o);
                }

                return out;
            }

            juce::var masterState()
            {
                auto* vol = ctx.edit != nullptr ? mainVolume() : nullptr;
                const auto sent = (int) lastFaderPos[deviceIdx][8];
                return object ({ { "volumeDb", vol != nullptr ? juce::var (std::round (faderSetDb (*vol) * 100.0) / 100.0) : juce::var() },
                                 { "faderOut", sent == 0x7fffffff ? juce::var() : juce::var (sent) } });
            }
        };

        // Extender: the engine initialises it 100 ms after its ports change
        // (ExternalController timer) and writes its start text over the whole
        // display — often after the track names of the next tick. Its own
        // updateDeviceState has no channels, so the names would never come
        // back: the next tick sends them again.
        struct UnidawXt : public te::MackieXT
        {
            using te::MackieXT::MackieXT;

            void initialiseDevice (bool connect) override
            {
                te::MackieXT::initialiseDevice (connect);

                if (auto* mcu = state().surface)
                    mcu->trackNames.clear();
            }
        };

        //======================================================================
        // Ports: the engine's MIDI devices (a test instance only the loopback)
        juce::StringArray inputPorts (DawdContext& ctx)
        {
            juce::StringArray out;

            for (auto& d : ctx.engine->getDeviceManager().getMidiInDevices())
                if (dynamic_cast<te::PhysicalMidiInputDevice*> (d.get()) != nullptr)
                    if (! ctx.midiLoopbackOnly || isMidiLoopbackPort (d->getName()))
                        out.addIfNotAlreadyThere (d->getName());

            return out;
        }

        juce::StringArray outputPorts (DawdContext& ctx)
        {
            juce::StringArray out;
            auto& dm = ctx.engine->getDeviceManager();

            for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
                if (auto* d = dm.getMidiOutDevice (i))
                    if (! ctx.midiLoopbackOnly || isMidiLoopbackPort (d->getName()))
                        out.addIfNotAlreadyThere (d->getName());

            return out;
        }

        // A chosen port must be open: enable it (the engine reopens the device list)
        void enablePort (DawdContext& ctx, const juce::String& name, bool input)
        {
            auto& dm = ctx.engine->getDeviceManager();
            bool changed = false;

            if (input)
            {
                for (auto& d : dm.getMidiInDevices())
                    if (d->getName() == name && ! d->isEnabled())
                        d->setEnabled (true), changed = true;
            }
            else
            {
                for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
                    if (auto* d = dm.getMidiOutDevice (i); d != nullptr && d->getName() == name && ! d->isEnabled())
                        d->setEnabled (true), changed = true;
            }

            if (changed)
            {
                dm.dispatchPendingUpdates();
                juce::Timer::callPendingTimersSynchronously();
            }
        }

        // An output the MCU lets go of: the engine kept the lit LEDs as
        // sounding notes of the port (MidiOutputDevice::fireMessage) and sends
        // their note-offs and CC 123/121 at its next stop or edit change — on
        // the loopback in the middle of another test. Send them now, with the
        // command that lets go of the port.
        void releaseOutput (DawdContext& ctx, const juce::String& name)
        {
            auto& dm = ctx.engine->getDeviceManager();

            for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
                if (auto* d = dm.getMidiOutDevice (i); d != nullptr && d->getName() == name)
                    d->sendNoteOffMessages();
        }

        juce::var portsOf (te::ExternalController& ec)
        {
            return object ({ { "input", ec.getMidiInputDevice (0) }, { "output", ec.getBackChannelDevice (0) },
                             { "connected", ec.isEnabled() } });
        }

        juce::var status (DawdContext& ctx)
        {
            auto& s = state();
            auto* ec = s.controller;
            auto* mcu = s.surface;
            juce::Array<juce::var> ins, outs, xts;

            for (auto& n : inputPorts (ctx))
                ins.add (n);

            for (auto& n : outputPorts (ctx))
                outs.add (n);

            for (size_t i = 0; i < s.extenders.size(); ++i)
            {
                auto x = portsOf (*s.extenders[i]);
                x.getDynamicObject()->setProperty ("xt", (int) i + 1);
                x.getDynamicObject()->setProperty ("firstChannel", 8 * ((int) i + 1) + 1);
                xts.add (x);
            }

            auto r = resultObj (true, { { "input", ec->getMidiInputDevice (0) }, { "output", ec->getBackChannelDevice (0) },
                                        { "connected", ec->isEnabled() }, { "inputs", ins }, { "outputs", outs },
                                        { "bank", mcu != nullptr ? mcu->bank() : 0 },
                                        { "extenders", xts } });
            auto* o = r.getDynamicObject();

            if (mcu != nullptr)
            {
                mcu->syncEdit();
                o->setProperty ("channels", mcu->channels());
                o->setProperty ("master", mcu->masterState());
                o->setProperty ("received", mcu->received);
                o->setProperty ("ran", mcu->ran);
                o->setProperty ("failed", mcu->failed);
                o->setProperty ("ignored", mcu->ignored);
                o->setProperty ("echoes", mcu->echoes);

                if (mcu->last.isObject())
                    o->setProperty ("last", mcu->last);
            }

            return r;
        }

        // Name of the device that has a port already ("" = none of them)
        juce::String holderOf (const juce::String& port, bool input, te::ExternalController* except)
        {
            auto& s = state();
            auto uses = [&] (te::ExternalController* ec)
            {
                return ec != nullptr && ec != except && port.isNotEmpty()
                    && (input ? ec->getMidiInputDevice (0) : ec->getBackChannelDevice (0)) == port;
            };

            if (uses (s.controller))
                return "the Mackie Control";

            for (size_t i = 0; i < s.extenders.size(); ++i)
                if (uses (s.extenders[i]))
                    return "extender " + juce::String ((int) i + 1);

            return {};
        }

        // input/output of one device (MCU or XT): "" = done, otherwise the error
        juce::String setPorts (DawdContext& ctx, te::ExternalController& ec, const juce::var& cmd)
        {
            const bool hasIn = cmd.hasProperty ("input"), hasOut = cmd.hasProperty ("output");
            auto inV = cmd.getProperty ("input", ec.getMidiInputDevice (0));
            auto outV = cmd.getProperty ("output", {});

            if (! inV.isString())
                return "input must be the name of a MIDI input (mackie lists them in inputs) or \"\" for off";

            if (hasOut && ! outV.isString())
                return "output must be the name of a MIDI output (mackie lists them in outputs) or \"\" for none";

            const auto input = inV.toString().trim();
            auto ins = inputPorts (ctx), outs = outputPorts (ctx);

            if (input.isNotEmpty() && ! ins.contains (input))
                return "unknown MIDI input '" + input + "' (inputs: " + (ins.isEmpty() ? juce::String ("none") : ins.joinIntoString (", ")) + ")";

            // Without output: the port of the same name when there is one (a device
            // usually has both), otherwise the one already set
            auto output = hasOut ? outV.toString().trim()
                                 : hasIn ? (outs.contains (input) ? input : juce::String()) : ec.getBackChannelDevice (0);

            if (output.isNotEmpty() && ! outs.contains (output))
                return "unknown MIDI output '" + output + "' (outputs: " + (outs.isEmpty() ? juce::String ("none") : outs.joinIntoString (", ")) + ")";

            // One port, one device: the engine would take it from the other one silently
            if (auto h = holderOf (input, true, &ec); h.isNotEmpty())
                return "MIDI input '" + input + "' is already used by " + h + ": set it to \"\" there first";

            if (auto h = holderOf (output, false, &ec); h.isNotEmpty())
                return "MIDI output '" + output + "' is already used by " + h + ": set it to \"\" there first";

            if (input.isNotEmpty())
                enablePort (ctx, input, true);

            if (output.isNotEmpty())
                enablePort (ctx, output, false);

            // Output first: the device starts with its back channel when the input connects
            const auto oldOutput = ec.getBackChannelDevice (0);

            if (output != oldOutput)
                ec.setBackChannelDevice (0, output);

            if (input != ec.getMidiInputDevice (0))
                ec.setMidiInputDevice (0, input);

            if (oldOutput.isNotEmpty() && oldOutput != output)
                releaseOutput (ctx, oldOutput);

            return {};
        }

        // Number of extenders (XT 1..n = device index 1..n, channels 9..8 * (n + 1));
        // the engine keeps it in Settings.xml (xtCount) like the ports
        void setExtenders (DawdContext& ctx, int n)
        {
            auto& s = state();
            auto& ecm = ctx.engine->getExternalControllerManager();

            while ((int) s.extenders.size() > n)
            {
                auto* ec = s.extenders.back();
                const auto out = ec->getBackChannelDevice (0);

                // Ports off first: an extender added later starts without them
                ec->setMidiInputDevice (0, {});
                ec->setBackChannelDevice (0, {});

                if (out.isNotEmpty())
                    releaseOutput (ctx, out);

                s.extenders.pop_back();
                ecm.deleteController (ec);
            }

            while ((int) s.extenders.size() < n && s.surface != nullptr)
            {
                const int i = (int) s.extenders.size();
                auto* xt = new UnidawXt (ecm, *s.surface, i);
                xt->setDeviceIndex (i + 1);

                if (auto* ec = ecm.addController (xt))
                    s.extenders.push_back (ec);
                else
                    break;
            }

            ctx.engine->getPropertyStorage().setProperty (te::SettingID::xtCount, (int) s.extenders.size());
        }
    }

    void mackieStartup (DawdContext& ctx)
    {
        auto& s = state();
        auto& ecm = ctx.engine->getExternalControllerManager();
        s.ctx = &ctx;

        // Channel strips = user tracks without lanes, in the order of the song
        ecm.isVisibleOnControlSurface = [] (const te::Track& t) { return isChannelTrack (t); };

        auto* mcu = new UnidawMcu (ecm, ctx);
        s.surface = mcu;
        s.controller = ecm.addController (mcu);   // reads the ports kept in Settings.xml
        setExtenders (ctx, juce::jlimit (0, maxExtenders, (int) ctx.engine->getPropertyStorage().getProperty (te::SettingID::xtCount, 0)));
        mcu->syncEdit();
    }

    void mackieShutdown (DawdContext& ctx)
    {
        auto& s = state();
        auto& ecm = ctx.engine->getExternalControllerManager();
        ecm.setCurrentEdit (nullptr, nullptr);

        // Extenders first: they unregister from the MCU (without touching the kept count)
        for (auto it = s.extenders.rbegin(); it != s.extenders.rend(); ++it)
            ecm.deleteController (*it);

        s.extenders.clear();

        if (s.controller != nullptr)
            ecm.deleteController (s.controller);

        s.controller = nullptr;
        s.surface = nullptr;
    }

    bool mackieOwnsInput (const juce::String& name)
    {
        auto& s = state();

        // The loopback stays a normal input (test instance)
        if (name.isEmpty() || isMidiLoopbackPort (name))
            return false;

        if (s.controller != nullptr && s.controller->getMidiInputDevice (0) == name)
            return true;

        for (auto* ec : s.extenders)
            if (ec->getMidiInputDevice (0) == name)
                return true;

        return false;
    }

    juce::var mackieSettings (DawdContext& ctx, const juce::var& cmd)
    {
        auto& s = state();

        if (s.controller == nullptr)
            return fail ("Mackie Control not started");

        auto& dm = ctx.engine->getDeviceManager();

        // The ALSA sequencer shows up in the device list only after a moment
        // (PipeWire): rescan with retries before reporting no port
        if (dm.getMidiInDevices().empty() && ctx.audioOpen)
            for (int i = 0; i < 20 && dm.getMidiInDevices().empty(); ++i)
            {
                dm.rescanMidiDeviceList();
                juce::Thread::sleep (100);
                juce::Timer::callPendingTimersSynchronously();
            }

        const bool hasPorts = cmd.hasProperty ("input") || cmd.hasProperty ("output");

        if (! hasPorts && ! cmd.hasProperty ("extenders") && ! cmd.hasProperty ("xt"))
            return status (ctx);

        // Check the numbers before changing anything
        int count = (int) s.extenders.size();

        if (cmd.hasProperty ("extenders"))
        {
            auto v = cmd.getProperty ("extenders", {});

            if (! (v.isInt() || v.isInt64() || v.isDouble()) || (double) v != std::floor ((double) v)
                || (double) v < 0 || (double) v > maxExtenders)
                return fail ("extenders must be 0.." + juce::String (maxExtenders) + " (Mackie Control XT next to the MCU, 8 channels each)");

            count = (int) v;
        }

        te::ExternalController* target = s.controller;

        if (cmd.hasProperty ("xt"))
        {
            auto v = cmd.getProperty ("xt", {});
            const int k = (v.isInt() || v.isInt64() || v.isDouble()) && (double) v == std::floor ((double) v) ? (int) v : -1;

            if (k < 1 || k > count)
                return fail (count == 0 ? juce::String ("no extender: set extenders (1.." + juce::String (maxExtenders) + ") first")
                                        : "xt must be 1.." + juce::String (count) + " (extenders: " + juce::String (count) + ")");

            if (! hasPorts)
                return fail ("xt needs input or output");
        }

        if (count != (int) s.extenders.size())
            setExtenders (ctx, count);

        if (cmd.hasProperty ("xt"))
            target = s.extenders[(size_t) (int) cmd.getProperty ("xt", 1) - 1];

        if (hasPorts)
            if (auto err = setPorts (ctx, *target, cmd); err.isNotEmpty())
                return fail (err);

        if (auto* mcu = s.surface)
        {
            mcu->syncEdit();
            mcu->trackNames.clear();   // the next tick sends names and faders
        }

        return status (ctx);
    }
}
