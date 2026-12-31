#include "Ops.h"
#include "../Progress.h"
#include "../Origins.h"
#include "AnalysisSource.h"
#include "../EngineHelpers.h"
#include "../Ara.h"
#include "../ClipChain.h"
#include "../Transcription.h"
#include "../VoiceAnalysis.h"
#include "../SampleLibrary.h"
#include "../Slicing.h"
#include "../SoundFeatures.h"
#include "../PluginSettings.h"
#include "../Girder.h"
#include "../Hearth.h"
#include "../HitShaper.h"
#include "../ExternalMidi.h"
#include "../InstrumentLayers.h"
#include "../Limiter.h"
#include "../Saturator.h"
#include "../Ember.h"
#include "../Furnace.h"
#include "../BlastFurnace.h"
#include "../Ripple.h"
#include "../Sway.h"
#include "../Prowl.h"
#include "../TwinProwl.h"
#include "../Eddy.h"
#include "../Clangor.h"
#include "../Flank.h"
#include "../Guise.h"
#include "../Rung.h"
#include "../Modular.h"
#include "../ModMatrix.h"
#include "../SplitFlank.h"
#include "../Relay.h"
#include "../Oxbow.h"
#include "../Skein.h"
#include "../Encore.h"
#include "../Refrain.h"
#include "../Sheen.h"
#include "../Broadsheet.h"
#include "../Rotunda.h"
#include "../Shard.h"
#include "../Stairwell.h"
#include "../ToneDrive.h"
#include "../CrestClipper.h"
#include "../Gravel.h"
#include "../Sidechain.h"
#include "../MusicAnalysis.h"
#include "../PluginProfiles.h"
#include "../Presets.h"
#include "../PluginWindows.h"
#include "../PluginSandbox.h"

#include <atomic>
#include <future>
#include <iostream>
#include <map>
#include <mutex>

// Processing at the node: plugins, parameters, render and analysis. Upcoming
// AI options (bounce, quantize, stems ...) land here as further handlers.
namespace dawd
{
    namespace
    {
        // Render options from the command into the renderer parameters: format
        // (name or file extension), sample rate, bit depth, dither, range
        // (section or start/end), tail, normalize, trim silence.
        // Without options as before: WAV, 24 bit, 44.1 kHz, full length.
        // Returns: error text or "" (API contract).
        juce::String applyRenderOptions (DawdContext& ctx, const juce::var& cmd, te::Renderer::Parameters& r)
        {
            auto& fm = ctx.engine->getAudioFileFormatManager();
            auto formatName = cmd.getProperty ("format", {}).toString().toLowerCase();

            if (formatName.isEmpty())
                formatName = r.destFile.getFileExtension().trimCharactersAtStart (".").toLowerCase();

            if (formatName.isEmpty() || formatName == "wave")
                formatName = "wav";

            if (formatName == "aif")
                formatName = "aiff";

            juce::AudioFormat* format = formatName == "wav"  ? fm.getWavFormat()
                                      : formatName == "aiff" ? fm.getAiffFormat()
                                      : formatName == "flac" ? fm.getFlacFormat()
                                      : formatName == "ogg"  ? fm.getOggFormat()
                                      : nullptr;

            if (formatName == "mp3")
                return "mp3 needs the LAME encoder, which is not installed; use wav, aiff, flac or ogg";

            if (format == nullptr)
                return "format must be wav, aiff, flac or ogg";

            auto sampleRate = (int) (double) cmd.getProperty ("sampleRate", 44100.0);

            if (sampleRate != 44100 && sampleRate != 48000 && sampleRate != 88200 && sampleRate != 96000)
                return "sampleRate must be 44100, 48000, 88200 or 96000";

            if (! format->getPossibleSampleRates().isEmpty() && ! format->getPossibleSampleRates().contains (sampleRate))
                return "sampleRate " + juce::String (sampleRate) + " is not supported by " + formatName;

            // Default 24 bit, otherwise the depth of the format (ogg only knows 32)
            auto depths = format->getPossibleBitDepths();
            auto bitDepth = cmd.hasProperty ("bitDepth") ? (int) (double) cmd.getProperty ("bitDepth", 24.0)
                                                         : (depths.contains (24) ? 24 : depths.getLast());

            if (! depths.contains (bitDepth))
            {
                juce::StringArray ds;

                for (auto d : depths)
                    ds.add (juce::String (d));

                return "bitDepth must be " + ds.joinIntoString (", ") + " for " + formatName;
            }

            r.audioFormat = format;
            r.sampleRateForAudio = sampleRate;
            r.bitDepth = bitDepth;
            r.ditheringEnabled = (bool) cmd.getProperty ("dither", bitDepth == 16);

            // Range: full length, a section or start/end in seconds —
            // in the edit of the render (also another node: renderNode, renderBatch)
            auto& edit = r.edit != nullptr ? *r.edit : *ctx.edit;
            r.time = { 0_tp, edit.getLength() };

            if (cmd.hasProperty ("section"))
            {
                auto name = cmd.getProperty ("section", {}).toString();
                double secStart = 0.0, secEnd = 0.0;   // a section or a subsection

                if (! namedRange (edit, name, secStart, secEnd))
                    return "no such section: " + name;

                r.time = { te::TimePosition::fromSeconds (secStart), te::TimePosition::fromSeconds (secEnd) };

                // start/end in addition: seconds from the start of the section (field test
                // 1f: describeVoice {section, track, start, end} silently took
                // the whole section)
                if (cmd.hasProperty ("start") || cmd.hasProperty ("end"))
                {
                    const double s0 = r.time.getStart().inSeconds(), len = r.time.getLength().inSeconds();
                    const double a = (double) cmd.getProperty ("start", 0.0), e = (double) cmd.getProperty ("end", len);

                    if (a < 0.0 || e <= a || a >= len)
                        return "with section, start/end are seconds from the section start: need 0 <= start < end, start < " + juce::String (len, 3);

                    r.time = { te::TimePosition::fromSeconds (s0 + a), te::TimePosition::fromSeconds (s0 + juce::jmin (e, len)) };
                }
            }
            else if (cmd.hasProperty ("start") || cmd.hasProperty ("end"))
            {
                auto start = (double) cmd.getProperty ("start", 0.0);
                auto end = (double) cmd.getProperty ("end", edit.getLength().inSeconds());

                if (start < 0.0 || end <= start)
                    return "need 0 <= start < end";

                r.time = { te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) };
            }

            // Tail after the range (reverb, delays)
            auto tail = (double) cmd.getProperty ("tail", 0.0);

            if (tail < 0.0 || tail > 30.0)
                return "tail must be 0..30 s";

            // endAllowance has no effect in the file render — extend the range itself
            r.time = r.time.withEnd (r.time.getEnd() + te::TimeDuration::fromSeconds (tail));

            auto normalize = cmd.getProperty ("normalize", {}).toString();

            if (normalize == "peak")
            {
                r.shouldNormalise = true;
                r.normaliseToLevelDb = (float) (double) cmd.getProperty ("level", -1.0);
            }
            else if (normalize == "lufs")
            {
                r.shouldNormaliseByLUFS = true;
                r.normaliseToLevelDb = (float) (double) cmd.getProperty ("level", -14.0);
                r.limitTruePeak = true;
                r.truePeakCeilingDb = -1.0f;
            }
            else if (normalize.isNotEmpty())
            {
                return "normalize must be peak or lufs";
            }
            else if (cmd.hasProperty ("level"))
            {
                // Formerly silently skipped (field test 1c: level -6.9 without
                // normalize gave -8.6 LUFS)
                return juce::String::fromUTF8 ("level needs normalize: \"lufs\" (integrated loudness, true peak <= -1 dB) or \"peak\" (sample peak)");
            }

            if (normalize.isNotEmpty() && (r.normaliseToLevelDb > 0.0f || r.normaliseToLevelDb < -60.0f))
                return "level must be -60..0";

            // channels: 1 = mono (sum of L and R, each at -6 dB), 2 = stereo
            if (cmd.hasProperty ("channels"))
            {
                const auto ch = cmd.getProperty ("channels", {});

                if (! (ch.isInt() || ch.isInt64() || ch.isDouble()) || ((double) ch != 1.0 && (double) ch != 2.0))
                    return "channels must be 1 (mono) or 2 (stereo)";

                r.mustRenderInMono = (double) ch == 1.0;
                r.canRenderInMono = r.mustRenderInMono;
            }

            r.trimSilenceAtEnds = (bool) cmd.getProperty ("trimSilence", false);
            r.checkNodesForAudio = ! (bool) cmd.getProperty ("force", false);
            return {};
        }

        // Tests: UNIDAW_RENDER_MISS_SIM=n counts the first n render tries of the
        // process as a cache miss (a real one needs a starved disk thread)
        bool simulatedCacheMiss()
        {
            static std::atomic<int> left { juce::SystemStats::getEnvironmentVariable ("UNIDAW_RENDER_MISS_SIM", "0").getIntValue() };
            return left.fetch_sub (1) > 0;
        }

        // How often the file cache was late so far. The engine keeps one flag for
        // all renders: a render on the message thread and a DetachedRender next to
        // it would clear each other's miss, a count both of them see does not
        int cacheMisses (te::Engine& engine)
        {
            static std::atomic<int> count { 0 };

            if (engine.getAudioFileManager().cache.hasCacheMissed (true))
                ++count;

            return count;
        }

        // Audio files reach the render through the engine's file cache, which
        // maps them on a background thread. A block whose data is not mapped
        // within the timeout (5 s) becomes silence without an error; the cache
        // only raises its miss flag. On a machine under heavy load this most
        // likely cost a frozen stem one block of 512 samples (2026-12-13:
        // -28.4 dB against the live stem, the median of one silent block in
        // that stem is -28.5 dB). Such a render runs again, at most three times
        constexpr int renderTries = 3;

        juce::String cacheMissText()
        {
            return "audio files were read too late for the render (machine under heavy load): "
                   + juce::String (renderTries) + " tries had silent gaps; try again";
        }

        // A prescan (prescanPlugins) is scanning in the scan child right now:
        // scanPlugins on the message thread then takes only what is in the
        // cache and does not start a second scan of the same files — that
        // scan would hold the message thread (search, an unknown plugin name
        // during the scan after the start)
        std::atomic<bool> prescanRunning { false };

        // Plugins the running scan has not found yet: they would be silent in
        // the file (loadPluginsFoundLate loads them when the scan is done)
        juce::String waitingForScanError (te::Edit& edit)
        {
            if (! prescanRunning)
                return {};

            juce::StringArray names;

            for (auto* p : te::getAllPlugins (edit, false))
                if (auto* ep = dynamic_cast<te::ExternalPlugin*> (p);
                    ep != nullptr && ep->getAudioPluginInstance() == nullptr && ep->desc.pluginFormatName.isEmpty())
                    names.addIfNotAlreadyThere (ep->getName());

            return names.isEmpty() ? juce::String()
                                   : names.joinIntoString (", ") + juce::String::fromUTF8 (" not loaded yet (the plugin scan is still running) — try again when listPlugins answers");
        }

        // Render with ready parameters, in steps: step (ms) renders at most about
        // that long, false = finished (error text or "").
        // keys: a render of only some clips hears the sidechain keys of the other
        // clips as in the mix — what is not in keys yet is recorded first, in a
        // render of its own (ARCHITECTURE.md, routing matrix, Sidechain)
        class RenderRun
        {
        public:
            RenderRun (DawdContext& c, te::Renderer::Parameters p, KeyTapes* keyTapes = nullptr)
                : ctx (c), r (std::move (p)), edit (r.edit != nullptr ? *r.edit : *c.edit), keys (keyTapes)   // also a second edit, loaded only for rendering (renderNode)
            {
                if (keys != nullptr)
                    keyed = modulesMissingKey (edit, r.allowedClips);
            }

            std::function<void()> beforeTry;   // before each try of the render itself, not of the keys

            bool step (double ms)
            {
                if (! keyed.isEmpty() && ! keysReady)
                    return stepKeys (ms);

                if (! begun)
                {
                    begun = true;

                    if ((error = begin()).isNotEmpty())
                        return false;
                }

                if (task == nullptr)
                {
                    // Every offline render starts from silence: voices and tails of the
                    // previous render sounded at the start of the next one (Surge "Cyber
                    // Pad", window 0.50-0.56 s: first -33.6, second -27.1 dB; decision
                    // 2026-12-11-analysis-render-from-silence)
                    silencePlugins (edit);
                    sandboxFailures = sandboxFailureCount (edit);
                    missed = false;

                    tapes = nullptr;   // a new try starts them again

                    if (! keyed.isEmpty())
                        tapes = std::make_unique<ScopedKeyTapes> (edit, *keys, keyed, recording);

                    if (beforeTry)
                        beforeTry();

                    task = te::render_utils::createRenderTask (r, "export", nullptr, nullptr);
                }

                const int misses = cacheMisses (*ctx.engine);
                error = "render failed";

                if (task != nullptr)
                {
                    const auto until = juce::Time::getMillisecondCounterHiRes() + ms;

                    while (task->runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain)
                        if (juce::Time::getMillisecondCounterHiRes() >= until)
                        {
                            missed = cacheMisses (*ctx.engine) != misses || missed;
                            progress = juce::jmax (progress, progressFrom + (1.0 - progressFrom) * (double) task->getCurrentTaskProgress());
                            return true;
                        }

                    error = task->errorMessage;
                }

                task = nullptr;
                missed = cacheMisses (*ctx.engine) != misses || missed;

                if (error.isEmpty() && (missed || simulatedCacheMiss()))
                {
                    r.destFile.deleteFile();   // the writer would append to the file with the gap

                    if (attempt < renderTries)
                    {
                        ++attempt;
                        std::cerr << "[render] " << r.destFile.getFileName()
                                  << ": audio files read too late (silent gap), rendering once more\n" << std::flush;
                        return true;
                    }

                    error = cacheMissText();
                }

                if (error.isEmpty() && ! r.destFile.existsAsFile())
                    error = "render failed";

                // Plugin sandbox: a block without an answer from the host process would be
                // silence in the file — then no file, but an error
                if (error.isEmpty() && sandboxFailureCount (edit) != sandboxFailures)
                {
                    r.destFile.deleteFile();
                    error = sandboxFailureText (edit);
                }

                tapes = nullptr;
                noListening = nullptr;
                status = nullptr;
                return false;
            }

            juce::String error;
            double progress = 0.0;

        private:
            // The render of the clips behind the keys. False only on an error
            bool stepKeys (double ms)
            {
                if (keyRun == nullptr)
                {
                    juce::StringArray todo;

                    for (auto& id : keyed)
                        if (keys->count (id) == 0)
                            todo.add (id);

                    if (todo.isEmpty())
                    {
                        keysReady = true;
                        return true;
                    }

                    auto p = r;
                    p.allowedClips = clipsOfKeys (edit, todo);
                    keyFile = std::make_unique<juce::TemporaryFile> (uniqueTempFile ("dawd-key", ".wav"));
                    p.destFile = keyFile->getFile();
                    p.audioFormat = ctx.engine->getAudioFileFormatManager().getWavFormat();
                    p.bitDepth = 32;
                    p.shouldNormalise = p.shouldNormaliseByRMS = p.shouldNormaliseByLUFS = p.trimSilenceAtEnds = false;
                    p.checkNodesForAudio = false;

                    for (auto& id : todo)
                        (*keys)[id] = std::make_shared<KeyTape> (r.time.getStart(), r.sampleRateForAudio);

                    keyRun = std::make_unique<RenderRun> (ctx, p);
                    keyRun->keys = keys;
                    keyRun->keyed = todo;
                    keyRun->keysReady = keyRun->recording = true;
                }

                if (keyRun->step (ms))
                {
                    progress = keyRun->progress / 2.0;
                    return true;
                }

                if ((error = keyRun->error).isNotEmpty())
                    error = "sidechain key: " + error;

                keyRun = nullptr;
                keyFile = nullptr;
                keysReady = true;
                progressFrom = progress = 0.5;
                return error.isEmpty();
            }

            juce::String begin()
            {
                // The writer appends to an existing file (the WAV header then
                // still shows the old content) — a second export of the same node
                // would deliver the old state
                if (r.destFile.existsAsFile() && ! r.destFile.deleteFile())
                    return "cannot overwrite " + r.destFile.getFullPathName();

                if (! r.destFile.getParentDirectory().createDirectory().wasOk())
                    return "cannot create " + r.destFile.getParentDirectory().getFullPathName();

                // Main is stereo, the graph can be wider: a sidechain carries its key
                // on channels 3/4 (Sidechain.h), and without this the engine wrote
                // a file with four channels. Mono (mustRenderInMono) sums these two
                r.channelConfig = te::ChannelConfiguration::stereo();

                // If a file this render reads is missing, the engine waits 5 s for
                // it per block — return with an error first (
                // 2026-10-26). All offline renders
                // (render, analysis, freeze, processClip, bounce) pass through here
                if (auto missing = missingMediaError (missingMedia (edit, &r)); missing.isNotEmpty())
                    return missing;

                if (auto waiting = waitingForScanError (edit); waiting.isNotEmpty())
                    return waiting;

                // Reverse copies must be finished, otherwise the original sounds;
                // samplers must have built their sounds (field test 1d)
                settlePlugins (edit);
                waitForClipRenders (edit);

                // ScopedRenderStatus as in renderToFile: releases the playback
                // context before the render graph is built (otherwise
                // "Rendering whilst attached to audio device" — the device
                // stays silent afterwards), and brings it back afterwards.
                status = std::make_unique<te::Edit::ScopedRenderStatus> (edit, true);
                noListening = std::make_unique<ScopedListeningOff> (ctx, edit);   // solo/mute are listening aids, not mix
                return {};
            }

            DawdContext& ctx;
            te::Renderer::Parameters r;
            te::Edit& edit;
            std::unique_ptr<te::Edit::ScopedRenderStatus> status;
            std::unique_ptr<ScopedListeningOff> noListening;
            KeyTapes* keys = nullptr;
            juce::StringArray keyed;                   // modules that get their key from keys (recording: into keys)
            std::unique_ptr<RenderRun> keyRun;
            std::unique_ptr<juce::TemporaryFile> keyFile;
            std::unique_ptr<ScopedKeyTapes> tapes;
            std::unique_ptr<te::Renderer::RenderTask> task;   // goes before the ones above
            double progressFrom = 0.0;
            int attempt = 1, sandboxFailures = 0;
            bool begun = false, missed = false, keysReady = false, recording = false;
        };

        // Render with ready parameters; error text or ""
        juce::String runRender (DawdContext& ctx, const te::Renderer::Parameters& r, KeyTapes* keys = nullptr)
        {
            RenderRun run (ctx, r, keys);

            while (run.step (1.0e9)) {}

            return run.error;
        }

        // Integer files (16/24 bit) clip everything above 0 dBFS, the
        // analysis computes in float and does not see it (Q5-c,
        // 2026-10-25). Counts samples in runs of 3 or more at full scale — a
        // single peak sample at 0 dBFS is no clipping (threshold
        // chosen, not proven)
        juce::int64 clippedSamples (const te::Renderer::Parameters& r)
        {
            if (r.bitDepth > 24)
                return 0;

            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (r.destFile));

            if (reader == nullptr)
                return 0;

            const float full = 1.0f - 1.5f / (float) (1 << (r.bitDepth - 1));
            const int channels = (int) reader->numChannels;
            juce::AudioBuffer<float> buf (channels, 65536);
            std::vector<int> run ((size_t) channels, 0);
            juce::int64 clipped = 0;

            for (juce::int64 pos = 0; pos < reader->lengthInSamples; pos += buf.getNumSamples())
            {
                const int n = (int) std::min ((juce::int64) buf.getNumSamples(), reader->lengthInSamples - pos);
                reader->read (&buf, 0, n, pos, true, true);

                for (int c = 0; c < channels; ++c)
                    for (int i = 0; i < n; ++i)
                    {
                        if (std::abs (buf.getSample (c, i)) < full)
                            run[(size_t) c] = 0;
                        else if (++run[(size_t) c] == 3)
                            clipped += 3;
                        else if (run[(size_t) c] > 3)
                            ++clipped;
                    }
            }

            return clipped;
        }

        juce::var renderResult (const te::Renderer::Parameters& r)
        {
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (r.destFile));

            auto o = resultObj (true, { { "file", r.destFile.getFullPathName() },
                                        { "bytes", (juce::int64) r.destFile.getSize() },
                                        { "format", r.audioFormat->getFormatName() },
                                        { "sampleRate", r.sampleRateForAudio },
                                        { "bitDepth", r.bitDepth },
                                        { "channels", reader != nullptr ? (int) reader->numChannels : 0 },
                                        { "start", r.time.getStart().inSeconds() },
                                        { "end", r.time.getEnd().inSeconds() } });

            if (auto n = clippedSamples (r); n > 0)
            {
                o.getDynamicObject()->setProperty ("clippedSamples", n);
                o.getDynamicObject()->setProperty ("hints", juce::Array<juce::var> { juce::String (n) + " samples clipped: the "
                    + juce::String (r.bitDepth) + juce::String::fromUTF8 ("-bit file cuts everything above 0 dBFS (analysis does not) — lower the mix or a limiter ceiling, use normalize, or bitDepth 32") });
            }

            return o;
        }
    }

    namespace
    {
        // Bypass a module for one render: its rack, not the plugin
        // inside. A disabled plugin in the rack stays in the render graph
        // and keeps reporting its latency without delaying (only external
        // plugins compensate for it); the render throws away the reported latency
        // at the start — the track was early by that amount (limiter 78 samples,
        // pitch shifter 8192; package 13, D2). A disabled rack drops
        // out of the graph completely (as with freezing).
        te::Plugin* bypassTarget (te::AudioTrack& moduleTrack)
        {
            if (auto* rack = moduleRackOf (moduleTrack))
                return rack;

            return modulePlugin (moduleTrack);
        }

        // Bypass the master chain for a partial render (clip: level-true as in the
        // mix, like the stems), afterwards as before; on = false leaves it on
        struct ScopedMasterBypass
        {
            ScopedMasterBypass (te::Edit& edit, bool on)
            {
                if (on)
                    for (auto& id : masterModules (edit))
                        if (auto* mt = findModuleTrack (edit, id))
                            if (auto* p = bypassTarget (*mt); p != nullptr && p->isEnabled())
                            {
                                p->state.setProperty (te::IDs::enabled, false, nullptr);
                                bypassed.add (p);
                            }
            }

            ~ScopedMasterBypass()
            {
                for (auto* p : bypassed)
                    p->state.setProperty (te::IDs::enabled, true, nullptr);
            }

            juce::Array<te::Plugin*> bypassed;
        };

        // Clip render (render {track, name}): only this clip, through the
        // routing of its track up to main (chain, groups, sends) — a
        // MIDI clip only sounds through its instrument, a raw audio clip
        // is already a file. Without master chain like the stems (master:
        // true includes it). Range = the clip, tail appends the tail. A
        // clip on a muted lane (other take) sounds for the render.
        // Error text or ""
        juce::String setupClipRender (DawdContext& ctx, const juce::var& cmd, te::Renderer::Parameters& r,
                                      te::AudioTrack*& unmute)
        {
            if (! cmd.hasProperty ("name"))
                return "track needs name (a clip); for a whole track use renderStems or analyze {track}";

            if (! cmd.hasProperty ("track"))
                return "name (a clip) needs track";

            if (cmd.hasProperty ("section") || cmd.hasProperty ("start") || cmd.hasProperty ("end"))
                return "section/start/end limit a song render, not a clip (the clip is the range; tail adds the decay)";

            auto& edit = *ctx.edit;
            auto users = userTracks (edit);
            const int ti = (int) cmd.getProperty ("track", -1);

            if (ti < 0 || ti >= users.size())
                return "no such track: " + cmd.getProperty ("track", {}).toString();

            auto name = cmd.getProperty ("name", {}).toString();
            auto* clip = findClipByName (*users[ti], name);

            if (clip == nullptr)
                return "no such clip: " + name;

            auto* group = laneGroupOf (*users[ti]) != nullptr ? laneGroupOf (*users[ti]) : users[ti];

            if (auto err = frozenTrackError (ctx, users.indexOf (group)); err.isNotEmpty())
                return err;

            r.allowedClips.add (clip);
            const auto tail = te::TimeDuration::fromSeconds ((double) cmd.getProperty ("tail", 0.0));
            r.time = { clip->getPosition().getStart(), clip->getPosition().getEnd() + tail };
            r.checkNodesForAudio = false;   // synth graph: the engine's precheck fails otherwise
            r.canRenderInMono = false;

            if (users[ti]->isMuted (false))
                unmute = users[ti];

            return {};
        }
    }

    juce::String renderWithParams (DawdContext& ctx, te::Renderer::Parameters& r)
    {
        return runRender (ctx, r);
    }

    // The same steps as runRender, spread over two threads
    struct DetachedRender::State
    {
        State (DawdContext& c, const te::Renderer::Parameters& p) : ctx (c), r (p), status (*p.edit, false) {}

        DawdContext& ctx;
        te::Renderer::Parameters r;
        const te::Edit::ScopedRenderStatus status;
        std::unique_ptr<te::Renderer::RenderTask> task;   // before status: it holds the graph
        juce::ThreadPoolJob::JobStatus job = juce::ThreadPoolJob::jobHasFinished;
        int tries = 0, misses = 0;
        juce::int64 sandboxFailures = 0;
    };

    DetachedRender::DetachedRender (DawdContext& ctx, const te::Renderer::Parameters& r)
        : state (std::make_unique<State> (ctx, r))
    {
        state->r.channelConfig = te::ChannelConfiguration::stereo();
    }

    DetachedRender::~DetachedRender() = default;

    juce::String DetachedRender::start()
    {
        auto& s = *state;
        auto& edit = *s.r.edit;

        if (s.r.destFile.existsAsFile() && ! s.r.destFile.deleteFile())
            return "cannot overwrite " + s.r.destFile.getFullPathName();

        if (auto missing = missingMediaError (missingMedia (edit, &s.r)); missing.isNotEmpty())
            return missing;

        if (auto waiting = waitingForScanError (edit); waiting.isNotEmpty())
            return waiting;

        settlePlugins (edit);
        silencePlugins (edit);
        s.sandboxFailures = sandboxFailureCount (edit);
        s.misses = cacheMisses (*s.ctx.engine);
        ++s.tries;
        s.task = te::render_utils::createRenderTask (s.r, "export", nullptr, nullptr);

        if (s.task == nullptr)
            return "render failed";

        s.job = s.task->runJob();   // sets the graph up, which belongs on the message thread
        return {};
    }

    void DetachedRender::run()
    {
        while (state->job == juce::ThreadPoolJob::jobNeedsRunningAgain && ! juce::Thread::currentThreadShouldExit())
            state->job = state->task->runJob();
    }

    bool DetachedRender::finish (juce::String& error)
    {
        auto& s = *state;
        error = s.task->errorMessage;
        s.task = nullptr;   // closes the file

        if (error.isEmpty() && (cacheMisses (*s.ctx.engine) != s.misses || simulatedCacheMiss()))
        {
            s.r.destFile.deleteFile();

            if (s.tries < renderTries)
                return false;

            error = cacheMissText();
        }

        if (error.isEmpty() && ! s.r.destFile.existsAsFile())
            error = "render failed";

        if (error.isEmpty() && sandboxFailureCount (*s.r.edit) != s.sandboxFailures)
        {
            s.r.destFile.deleteFile();
            error = sandboxFailureText (*s.r.edit);
        }

        return true;
    }

    juce::var opRender (DawdContext& ctx, const juce::var& cmd)
    {
        auto path = cmd.getProperty ("file", {}).toString();
        auto fail = [&] (const juce::String& err) { return resultObj (false, { { "file", path }, { "error", err }, { "bytes", 0 } }); };

        te::Renderer::Parameters r (*ctx.edit);
        r.destFile = juce::File (path);
        r.blockSizeForAudio = 512;
        r.tracksToDo.setRange (0, (int) te::getAllTracks (*ctx.edit).size(), true);

        if (auto err = applyRenderOptions (ctx, cmd, r); err.isNotEmpty())
            return fail (err);

        const bool clip = cmd.hasProperty ("track") || cmd.hasProperty ("name");
        te::AudioTrack* unmute = nullptr;

        if (clip)
            if (auto err = setupClipRender (ctx, cmd, r, unmute); err.isNotEmpty())
                return fail (err);

        const ScopedMasterBypass master (*ctx.edit, clip && ! (bool) cmd.getProperty ("master", false));

        if (unmute != nullptr)
            unmute->setMute (false);

        KeyTapes keys;
        auto err = runRender (ctx, r, &keys);

        if (unmute != nullptr)
            unmute->setMute (true);

        if (err.isNotEmpty())
            return fail (err);

        auto o = renderResult (r);
        o.getDynamicObject()->setProperty ("error", juce::String());

        if (clip)
        {
            o.getDynamicObject()->setProperty ("track", cmd.getProperty ("track", {}));
            o.getDynamicObject()->setProperty ("name", cmd.getProperty ("name", {}));

            if (! master.bypassed.isEmpty())
                o.getDynamicObject()->setProperty ("note", juce::String::fromUTF8 ("rendered without the master chain (level-true part); master: true renders it through"));
        }

        return o;
    }

    std::unique_ptr<te::Edit> loadEditForRender (DawdContext& ctx, const juce::File& editFile)
    {
        auto other = te::loadEditFromFile (*ctx.engine, editFile);

        if (other == nullptr)
            return {};

        other->editFileRetriever = [editFile] { return editFile; };
        other->filePathResolver = [editFile] (const juce::String& p) -> juce::File
        {
            if (juce::File::isAbsolutePath (p))
                return juce::File (p);

            auto viaChild = editFile.getChildFile (p);
            return viaChild.existsAsFile() ? viaChild : editFile.getSiblingFile (p);
        };
        relinkKitSamples (*other);
        ensureRouting (*other);
        applySectionTempos (*other);
        refreshAutoCrossfades (*other);   // the engine keeps fade lengths only in memory
        return other;
    }

    std::unique_ptr<te::Edit> copyEditForRender (DawdContext& ctx)
    {
        saveCurrentEdit (ctx);   // the state on disk = the one heard
        const auto file = te::EditFileOperations (*ctx.edit).getEditFile();
        return file.existsAsFile() ? loadEditForRender (ctx, file) : nullptr;
    }

    juce::var renderEditMix (DawdContext& ctx, te::Edit& edit, const juce::var& opts, const juce::File& dest)
    {
        te::Renderer::Parameters r (edit);
        r.destFile = dest;
        r.blockSizeForAudio = 512;
        r.tracksToDo.setRange (0, (int) te::getAllTracks (edit).size(), true);

        if (auto err = applyRenderOptions (ctx, opts, r); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        r.canRenderInMono = false;

        if (auto err = runRender (ctx, r); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return renderResult (r);
    }

    // Render of any node for the A/B comparison in the flow UI (node
    // switch during play): the node's edit is loaded additionally
    // (the open project stays as it is), rendered and stored under
    // renders/ of the project; key = node, section and state
    // of the edit file — an unchanged node does not render again.
    juce::var opRenderNode (DawdContext& ctx, const juce::var& cmd)
    {
        auto& t = *ctx.tree;
        const int id = (int) (double) cmd.getProperty ("node", (double) t.current);
        auto* n = t.find (id);

        if (n == nullptr)
            return resultObj (false, { { "error", "no such node: " + juce::String (id) } });

        if (ctx.edit == nullptr)
            return resultObj (false, { { "error", "no edit" } });   // applyRenderOptions reads the open edit

        if (id == t.current)
            saveCurrentEdit (ctx);   // the state on disk = the one heard

        auto editFile = t.projectDir.getChildFile (n->file);

        if (! editFile.existsAsFile())
            return resultObj (false, { { "error", "node " + juce::String (id) + " has no edit file" } });

        const auto section = cmd.getProperty ("section", {}).toString();
        auto key = "node-" + juce::String (id) + "-" + juce::String::toHexString (editFile.getLastModificationTime().toMilliseconds())
                   + (section.isNotEmpty() ? "-" + juce::File::createLegalFileName (section) : juce::String());
        auto out = t.projectDir.getChildFile ("renders").getChildFile (key + ".wav");
        auto res = [&] (bool cached)
        {
            return resultObj (true, { { "node", id }, { "file", out.getFullPathName() }, { "cached", cached }, { "label", n->label } });
        };

        if (out.existsAsFile())
            return res (true);

        // Clear away old renders of this node (other state)
        for (auto& f : out.getParentDirectory().findChildFiles (juce::File::findFiles, false, "node-" + juce::String (id) + "-*.wav"))
            if (section.isEmpty() ? f.getFileNameWithoutExtension().fromLastOccurrenceOf ("-", false, false).length() > 8
                                  : f.getFileName().endsWith ("-" + juce::File::createLegalFileName (section) + ".wav"))
                f.deleteFile();

        std::unique_ptr<te::Edit> other;
        te::Edit* edit = ctx.edit.get();

        if (id != t.current)
        {
            other = loadEditForRender (ctx, editFile);

            if (other == nullptr)
                return resultObj (false, { { "error", "cannot load node " + juce::String (id) } });

            edit = other.get();
        }

        te::Renderer::Parameters r (*edit);
        r.destFile = out;
        r.blockSizeForAudio = 512;
        r.tracksToDo.setRange (0, (int) te::getAllTracks (*edit).size(), true);
        r.canRenderInMono = false;

        if (auto err = applyRenderOptions (ctx, juce::var (new juce::DynamicObject()), r); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        r.edit = edit;
        r.checkNodesForAudio = false;   // a silent node is a comparison too
        r.time = te::TimeRange (te::TimePosition(), edit->getLength());

        if (section.isNotEmpty())
        {
            auto* sec = findSection (*edit, section);

            if (sec == nullptr)
                return resultObj (false, { { "error", "node " + juce::String (id) + " has no section " + section } });

            r.time = sec->getPosition().time;
        }

        if (auto err = runRender (ctx, r); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return res (false);
    }

    // Stems: one file per group track — the track with its lanes through its
    // routing (modules, buses, feedback) up to main. Filtering goes through the
    // clips (allowedClips): all tracks run into the void track, and the
    // renderer always includes child tracks of an allowed track — a
    // track selection (tracksToDo) therefore has no effect. Sound generators without
    // input (drones) would sound in every stem. Tracks without clips are
    // skipped. Stereo forced (deliverables), mono only with channels: 1.
    juce::var opRenderStems (DawdContext& ctx, const juce::var& cmd)
    {
        auto dir = juce::File (cmd.getProperty ("dir", {}).toString());

        if (cmd.getProperty ("dir", {}).toString().isEmpty())
            return resultObj (false, { { "error", "no dir" } });

        return renderStemsOf (ctx, *ctx.edit, cmd, dir);
    }

    juce::var renderStemsOf (DawdContext& ctx, te::Edit& edit, const juce::var& cmd, const juce::File& dir)
    {
        if (! dir.isDirectory() && ! dir.createDirectory().wasOk())
            return resultObj (false, { { "error", "cannot create dir: " + dir.getFullPathName() } });

        auto all = te::getAllTracks (edit);
        auto users = userTracks (edit);
        juce::Array<juce::var> stems, skipped;

        // Check format/options once (one file per stem follows)
        {
            te::Renderer::Parameters probe (edit);
            probe.destFile = dir.getChildFile ("probe." + cmd.getProperty ("format", "wav").toString());

            if (auto err = applyRenderOptions (ctx, cmd, probe); err.isNotEmpty())
                return resultObj (false, { { "error", err } });
        }

        // Stems without the master chain (field test 1e: each stem ran
        // through the limiter on its own and was louder than in the mix — not
        // level-true); master: true renders them through the chain
        juce::Array<te::Plugin*> bypassed;

        if (! (bool) cmd.getProperty ("master", false))
            for (auto& id : masterModules (edit))
                if (auto* mt = findModuleTrack (edit, id))
                    if (auto* p = bypassTarget (*mt); p != nullptr && p->isEnabled())
                    {
                        p->state.setProperty (te::IDs::enabled, false, nullptr);
                        bypassed.add (p);
                    }

        const juce::ScopeGuard restoreMaster { [&] { for (auto* p : bypassed) p->state.setProperty (te::IDs::enabled, true, nullptr); } };

        // groups: true (groups/submix) — one stem per group (the outermost,
        // with nested groups), the remaining tracks one by one: together
        // the stems make up the mix
        juce::StringArray stemGroups;
        juce::Array<int> grouped;

        if ((bool) cmd.getProperty ("groups", false))
            for (auto& g : groupIds (edit))
                if (groupPathOf (edit, g).groups.isEmpty())
                {
                    stemGroups.add (g);
                    grouped.addArray (groupMembers (edit, g, true));
                }

        KeyTapes keys;   // sidechain keys from other tracks, the same for every stem

        // One stem from the clips of the tracks with lanes (and frozen
        // audio); key/id/name are in the result. Error text or ""
        auto renderStem = [&] (const juce::Array<int>& tracks, const juce::String& fileName,
                               const juce::String& key, const juce::var& id, const juce::String& name) -> juce::String
        {
            juce::Array<te::AudioTrack*> members;
            int clips = 0;

            for (auto i : tracks)
            {
                auto* group = users[i];

                // Group = the track and its lanes
                for (auto* t : users)
                    if (t == group || laneGroupOf (*t) == group)
                    {
                        members.add (t);
                        clips += t->getClips().size();
                    }

                if (auto* ft = freezeTrackOf (edit, *group))   // frozen: the audio instead of the muted clips
                    members.add (ft);
            }

            if (clips == 0)
            {
                skipped.add (resultObj (true, { { key, id }, { "name", name }, { "reason", "no clips" } }));
                return {};
            }

            te::Renderer::Parameters r (edit);
            r.blockSizeForAudio = 512;
            r.tracksToDo.setRange (0, all.size(), true);

            for (auto* m : members)
                for (auto* c : m->getClips())
                    r.allowedClips.add (c);

            auto ext = cmd.getProperty ("format", {}).toString();
            r.destFile = dir.getChildFile (fileName + "." + (ext.isEmpty() ? juce::String ("wav") : ext.toLowerCase()));

            auto opts = cmd.clone();
            opts.getDynamicObject()->setProperty ("force", true);   // silent stems are not an error
            applyRenderOptions (ctx, opts, r);
            r.canRenderInMono = false;

            if (auto err = runRender (ctx, r, &keys); err.isNotEmpty())
                return name + ": " + err;

            auto o = renderResult (r);
            o.getDynamicObject()->setProperty (key, id);
            o.getDynamicObject()->setProperty ("name", name);
            o.getDynamicObject()->removeProperty ("ok");
            stems.add (o);
            return {};
        };

        for (int i = 0; i < users.size(); ++i)
        {
            if (laneGroupOf (*users[i]) != nullptr || grouped.contains (i))
                continue;

            if (auto err = renderStem ({ i }, juce::String (i + 1).paddedLeft ('0', 2) + " " + juce::File::createLegalFileName (users[i]->getName()),
                                       "track", i, users[i]->getName()); err.isNotEmpty())
                return resultObj (false, { { "error", err }, { "stems", stems } });
        }

        for (auto& g : stemGroups)
        {
            const auto name = moduleLabel (*findGroupTrack (edit, g));

            if (auto err = renderStem (groupMembers (edit, g, true), g + " " + juce::File::createLegalFileName (name), "group", g, name); err.isNotEmpty())
                return resultObj (false, { { "error", err }, { "stems", stems } });
        }

        auto res = resultObj (true, { { "dir", dir.getFullPathName() }, { "stems", stems }, { "skipped", skipped } });

        if (! bypassed.isEmpty())
            res.getDynamicObject()->setProperty ("note", juce::String::fromUTF8 ("rendered without the master chain (level-true parts); master: true renders each through it"));

        return res;
    }

    // Batch render (model: REAPER render matrix, Pro Tools Bounce Factory):
    // many variants in one run — nodes x ranges (song, sections) x
    // formats, per variant the mix or the stems; the remaining
    // render options apply to all. Files in dir: "n<id> <Label>[ -
    // <Section>].<ext>", stems in the folder "<the same name> stems". Other
    // nodes are loaded only for rendering (the open project stays as
    // it is), each once. A variant that fails (node without the
    // section) does not abort the run: it is listed in failed, ok is then
    // false. Runs synchronously (render on the message thread, like render);
    // GET /progress shows "render i/n" per node.
    juce::var opRenderBatch (DawdContext& ctx, const juce::var& cmd)
    {
        auto& t = *ctx.tree;
        auto fail = [] (const juce::String& e) { return resultObj (false, { { "error", e } }); };
        const auto dirText = cmd.getProperty ("dir", {}).toString();

        if (dirText.isEmpty())
            return fail ("no dir");

        if (! juce::File::isAbsolutePath (dirText))
            return fail ("dir must be an absolute path");

        if (cmd.hasProperty ("section") || cmd.hasProperty ("start") || cmd.hasProperty ("end") || cmd.hasProperty ("file"))
            return fail ("a batch takes sections (a list of names or \"each\") and song, not section/start/end/file");

        const juce::File dir (dirText);

        // Nodes (default: the open one)
        juce::Array<int> nodes;
        const auto nv = cmd.getProperty ("nodes", {});

        if (nv.isVoid())
            nodes.add (t.current);
        else if (! nv.isArray() || nv.size() == 0)
            return fail ("nodes must be a list of node ids");
        else
            for (auto& v : *nv.getArray())
            {
                const int id = (int) v;

                if (t.find (id) == nullptr)
                    return fail ("no such node: " + v.toString());

                nodes.addIfNotAlreadyThere (id);
            }

        // Formats (default: format or wav)
        juce::StringArray formats;
        const auto fv = cmd.getProperty ("formats", {});

        if (fv.isVoid())
            formats.add (cmd.getProperty ("format", "wav").toString().toLowerCase());
        else if (! fv.isArray() || fv.size() == 0)
            return fail ("formats must be a list like [\"wav\", \"flac\"]");
        else
            for (auto& v : *fv.getArray())
                formats.addIfNotAlreadyThere (v.toString().toLowerCase());

        // Ranges: sections (names or "each" = every section of the node),
        // song = the whole song (default: only without sections)
        const auto sv = cmd.getProperty ("sections", {});
        const bool each = sv.isString() && sv.toString() == "each";
        juce::StringArray sections;

        if (! sv.isVoid() && ! each)
        {
            if (! sv.isArray() || sv.size() == 0)
                return fail ("sections must be a list of section names or \"each\"");

            for (auto& v : *sv.getArray())
                sections.addIfNotAlreadyThere (v.toString());
        }

        const bool song = (bool) cmd.getProperty ("song", sv.isVoid());

        if (! song && sv.isVoid())
            return fail ("song: false needs sections");

        const bool stems = (bool) cmd.getProperty ("stems", false);

        // Options of a variant: everything from the command except the axes
        auto optsFor = [&] (const juce::String& format, const juce::String& section)
        {
            auto o = cmd.clone();
            auto* d = o.getDynamicObject();

            for (auto key : { "op", "dir", "nodes", "formats", "format", "sections", "song", "stems" })
                d->removeProperty (key);

            d->setProperty ("format", format);

            if (format == "ogg")
                d->removeProperty ("bitDepth");   // ogg has only its one depth

            if (section.isNotEmpty())
                d->setProperty ("section", section);

            return o;
        };

        // Check format and options up front — a typo does not cost a run
        for (auto& f : formats)
        {
            te::Renderer::Parameters probe (*ctx.edit);
            probe.destFile = dir.getChildFile ("probe." + f);

            if (auto err = applyRenderOptions (ctx, optsFor (f, {}), probe); err.isNotEmpty())
                return fail (err);
        }

        juce::Array<juce::var> renders, failed;
        const auto started = juce::Time::getMillisecondCounterHiRes();

        for (int ni = 0; ni < nodes.size(); ++ni)
        {
            const int id = nodes[ni];
            const auto label = t.find (id)->label;
            std::unique_ptr<te::Edit> other;
            te::Edit* edit = ctx.edit.get();
            auto item = [&] (const juce::String& format, const juce::String& section)
            {
                auto o = resultObj (true, { { "node", id }, { "label", label }, { "format", format } });
                o.getDynamicObject()->removeProperty ("ok");

                if (section.isNotEmpty())
                    o.getDynamicObject()->setProperty ("section", section);

                return o;
            };

            if (id != t.current)
            {
                ctx.load.setPhase ("loading node " + juce::String (id));
                other = loadEditForRender (ctx, t.projectDir.getChildFile (t.find (id)->file));

                if (other == nullptr)
                {
                    auto o = item ({}, {});
                    o.getDynamicObject()->setProperty ("error", "cannot load node " + juce::String (id));
                    failed.add (o);
                    continue;
                }

                edit = other.get();
            }

            juce::StringArray ranges;   // "" = the whole song

            if (song)
                ranges.add ({});

            if (each)
                for (auto* m : sortedSections (*edit))
                    ranges.add (m->getName());
            else
                ranges.addArray (sections);

            const auto base = "n" + juce::String (id) + " " + juce::File::createLegalFileName (label);
            int step = 0;

            for (auto& range : ranges)
                for (auto& format : formats)
                {
                    ctx.load.setPhase ("node " + juce::String (ni + 1) + "/" + juce::String (nodes.size())
                                       + ", render " + juce::String (++step) + "/" + juce::String (ranges.size() * formats.size()));
                    const auto name = base + (range.isNotEmpty() ? " - " + juce::File::createLegalFileName (range) : juce::String());
                    const auto opts = optsFor (format, range);
                    auto o = item (format, range);
                    auto* d = o.getDynamicObject();
                    auto r = stems ? renderStemsOf (ctx, *edit, opts, dir.getChildFile (name + " stems"))
                                   : renderEditMix (ctx, *edit, opts, dir.getChildFile (name + "." + format));

                    if (! (bool) r.getProperty ("ok", false))
                    {
                        d->setProperty ("error", r.getProperty ("error", {}));
                        failed.add (o);
                        continue;
                    }

                    if (auto* ro = r.getDynamicObject())
                        for (auto& p : ro->getProperties())
                            if (p.name.toString() != "ok" && p.name.toString() != "format")
                                d->setProperty (p.name, p.value);

                    renders.add (o);
                }
        }

        auto res = resultObj (failed.isEmpty(), { { "dir", dir.getFullPathName() }, { "renders", renders }, { "failed", failed },
                                                  { "renderSec", std::round ((juce::Time::getMillisecondCounterHiRes() - started) / 100.0) / 10.0 } });

        if (! failed.isEmpty())
            res.getDynamicObject()->setProperty ("error", juce::String (failed.size()) + " of " + juce::String (failed.size() + renders.size())
                                                          + " renders failed (see failed)");

        return res;
    }

    struct MixRender::Impl
    {
        Impl (DawdContext& c, te::Edit& e, juce::File d) : ctx (c), edit (e), r (e), dest (std::move (d)) {}

        ~Impl()
        {
            run = nullptr;
            restoreMaster();

            if (rendered != juce::File() && rendered != dest)
                rendered.deleteFile();
        }

        void restoreMaster()
        {
            for (auto& p : bypassed)
                p->state.setProperty (te::IDs::enabled, true, nullptr);

            bypassed.clear();
        }

        void begin (const MixRender& o)
        {
            // A track is measured without the master chain (field test 1c: every
            // track had the ceiling of the master limiter as true peak) — bypass the
            // modules briefly, without undo entry, afterwards as before
            if (o.track >= 0)
                for (auto& id : masterModules (edit))
                    if (auto* mt = findModuleTrack (edit, id))
                        if (auto* p = bypassTarget (*mt); p != nullptr && p->isEnabled())
                        {
                            p->state.setProperty (te::IDs::enabled, false, nullptr);
                            bypassed.push_back (p);
                        }

            // Fixed pre-roll (decision 2026-10-30-analyse-vorlauf): an instrument with a slow attack or reverb started
            // in the window from silence or with the rest of the previous render
            // (Surge "Cyber Pad", 2.00-2.06 s: -44 / -32 dB, full render -30.6).
            // Render up to 2 s before start as well (from 0 s), the file contains only
            // the window — for all callers, also files for the user.
            // A MIDI note that already sounds at start extends the pre-roll back to its
            // own start (at most 30 s before start): an envelope longer than 2 s
            // otherwise restarted at the pre-roll and was too quiet deep in a long note
            // (decision 2026-12-11-analysis-render-from-silence)
            // The same for the notes behind a sidechain key from another track
            window = r.time;
            auto heard = r.allowedClips;

            if (const auto keyed = modulesMissingKey (edit, r.allowedClips); ! keyed.isEmpty())
                heard.addArray (clipsOfKeys (edit, keyed));

            auto prerollStart = window.getStart().inSeconds() - 2.0;

            for (auto* t : te::getAudioTracks (edit))
                for (auto* c : t->getClips())
                    if (auto* mc = dynamic_cast<te::MidiClip*> (c);
                        mc != nullptr && ! mc->isMuted() && (heard.isEmpty() || heard.contains (c))
                        && mc->getEditTimeRange().contains (window.getStart()))
                        for (auto* n : mc->getSequence().getNotes())
                            if (auto nr = n->getEditTimeRange (*mc); nr.getStart() < window.getStart() && nr.getEnd() > window.getStart())
                                prerollStart = juce::jmin (prerollStart, juce::jmax (nr.getStart(), mc->getPosition().getStart()).inSeconds());

            prerollStart = juce::jmax (prerollStart, window.getStart().inSeconds() - 30.0);
            const auto preroll = te::TimeDuration::fromSeconds (window.getStart().inSeconds() - juce::jmax (0.0, prerollStart));
            rendered = dest;

            if (preroll > 0_td)
            {
                r.time = window.withStart (window.getStart() - preroll);
                rendered = uniqueTempFile ("dawd-preroll", ".wav");
                r.destFile = rendered;
            }

            run = std::make_unique<RenderRun> (ctx, r, &keys);

            // Limiters measure only the window (analyze: limiters), and not the
            // render of the sidechain keys before it
            run->beforeTry = [this]
            {
                for (auto& id : moduleIds (edit))
                    if (auto* mt = findModuleTrack (edit, id))
                        if (auto* l = dynamic_cast<LimiterPlugin*> (modulePlugin (*mt)))
                            l->resetStats (window.getStart().inSeconds());
            };
        }

        // The file without the pre-roll. Error text or ""
        juce::String cut()
        {
            if (rendered != dest)
            {
                std::unique_ptr<juce::AudioFormatReader> reader (
                    juce::WavAudioFormat().createReaderFor (new juce::FileInputStream (rendered), true));

                if (reader == nullptr)
                    return "cannot read render";

                const auto skip = juce::jmin (reader->lengthInSamples, (juce::int64) te::toSamples (window.getStart(), reader->sampleRate)
                                                                       - (juce::int64) te::toSamples (r.time.getStart(), reader->sampleRate));
                dest.deleteFile();   // otherwise the writer appends

                std::unique_ptr<juce::AudioFormatWriter> writer (
                    juce::WavAudioFormat().createWriterFor (new juce::FileOutputStream (dest), reader->sampleRate,
                                                            reader->numChannels, 32, {}, 0));

                if (writer == nullptr || ! writer->writeFromAudioReader (*reader, skip, reader->lengthInSamples - skip))
                    return "cannot write " + dest.getFullPathName();
            }

            return {};
        }

        DawdContext& ctx;
        te::Edit& edit;
        te::Renderer::Parameters r;
        juce::File dest, rendered;
        te::TimeRange window;
        std::vector<te::Plugin::Ptr> bypassed;
        KeyTapes keys;
        std::unique_ptr<RenderRun> run;
    };

    MixRender::MixRender (DawdContext& ctx, te::Edit& e, juce::File dest)
        : edit (e), impl (std::make_unique<Impl> (ctx, e, std::move (dest))) {}

    MixRender::~MixRender() = default;

    juce::String MixRender::open (const juce::var& cmd)
    {
        auto opts = cmd.clone();
        auto* o = opts.getDynamicObject();

        if (o == nullptr)
            return "bad command";

        for (auto key : { "format", "bitDepth", "normalize", "level", "trimSilence", "dither", "channels" })
            o->removeProperty (key);

        o->setProperty ("format", "wav");
        o->setProperty ("bitDepth", 32);
        o->setProperty ("force", true);

        auto& r = impl->r;
        r.destFile = impl->dest;
        r.blockSizeForAudio = 512;
        r.canRenderInMono = false;
        r.tracksToDo.setRange (0, (int) te::getAllTracks (edit).size(), true);

        if (auto err = applyRenderOptions (impl->ctx, opts, r); err.isNotEmpty())
            return err;

        track = -1;
        start = r.time.getStart().inSeconds();
        end = r.time.getEnd().inSeconds();

        if (cmd.hasProperty ("track"))
        {
            track = (int) (double) cmd.getProperty ("track", -1.0);
            auto users = userTracks (edit);

            if (track < 0 || track >= users.size())
                return "no such track: " + juce::String (track);

            auto* group = laneGroupOf (*users[track]) != nullptr ? laneGroupOf (*users[track]) : users[track];

            for (auto* t : users)
                if (t == group || laneGroupOf (*t) == group)
                    for (auto* c : t->getClips())
                        r.allowedClips.add (c);

            if (auto* ft = freezeTrackOf (edit, *group))   // frozen: the audio instead of the muted clips
                for (auto* c : ft->getClips())
                    r.allowedClips.add (c);

            if (r.allowedClips.isEmpty())
                return "track has no clips";
        }

        return {};
    }

    bool MixRender::step (double ms)
    {
        if (impl->run == nullptr)
            impl->begin (*this);

        if (impl->run->step (ms))
        {
            progress = impl->run->progress;
            return true;
        }

        error = impl->run->error;
        impl->run = nullptr;
        impl->restoreMaster();

        if (error.isEmpty())
            error = impl->cut();

        return false;
    }

    juce::String renderMixRange (DawdContext& ctx, const juce::var& cmd, const juce::File& dest,
                                 double& start, double& end, int& trackIndex)
    {
        MixRender render (ctx, *ctx.edit, dest);

        if (auto err = render.open (cmd); err.isNotEmpty())
            return err;

        while (render.step (1.0e9)) {}

        start = render.start;
        end = render.end;
        trackIndex = render.track;
        return render.error;
    }

    namespace
    {
        // Octave bands for the spectral balance (center frequencies in Hz)
        constexpr double bandCentres[] = { 31.5, 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0 };
        constexpr int numBands = (int) std::size (bandCentres);

        // Third-octave bands (nominal centres, IEC 61260; exact centre
        // 1000 * 2^((i - 16) / 3), edges at 2^(+-1/6) of it). Third i lies in
        // octave band i / 3.
        constexpr double thirdCentres[] = { 25.0, 31.5, 40.0, 50.0, 63.0, 80.0, 100.0, 125.0, 160.0, 200.0,
                                            250.0, 315.0, 400.0, 500.0, 630.0, 800.0, 1000.0, 1250.0, 1600.0, 2000.0,
                                            2500.0, 3150.0, 4000.0, 5000.0, 6300.0, 8000.0, 10000.0, 12500.0, 16000.0, 20000.0 };
        constexpr int numThirds = (int) std::size (thirdCentres);

        double round1 (double v) { return std::round (v * 10.0) / 10.0; }

        // Measurement of a range of an audio file: EBU R128 (LoudnessMeter of the
        // engine), RMS, spectral balance (octave bands in dB relative to the
        // total power — comparable independent of loudness).
        // Bands above 0.9 * Nyquist cannot be measured and are shown as null.
        juce::var measureReader (juce::AudioFormatReader& reader, juce::int64 start, juce::int64 length)
        {
            // Measure mono as dual mono (how it sounds over stereo) — the mix
            // is rendered in stereo, otherwise a mono reference would show 3 LU quieter
            const int chans = (int) juce::jmax (2u, reader.numChannels);
            constexpr int fftOrder = 12, fftSize = 1 << fftOrder;
            te::LoudnessMeter meter;
            meter.prepare (reader.sampleRate, chans, fftSize);
            juce::AudioBuffer<float> buf (chans, fftSize);
            juce::dsp::FFT fft (fftOrder);
            juce::dsp::WindowingFunction<float> window (fftSize, juce::dsp::WindowingFunction<float>::hann);
            std::vector<float> fftData (2 * fftSize);
            std::vector<double> power (fftSize / 2 + 1, 0.0), sidePower (fftSize / 2 + 1, 0.0);
            double sumSq = 0.0, sLL = 0.0, sRR = 0.0, sLR = 0.0;
            juce::int64 count = 0;
            length = juce::jmin (length, reader.lengthInSamples - start);

            // Per block (fftSize samples): power per octave band and level —
            // from this the dynamics per band (rangeDb) and the noise floor
            std::vector<std::array<double, numBands>> blockBands;
            std::vector<double> blockDb;
            std::array<double, numBands> frameBands {};

            // Sum up the spectrum of a signal onto acc (and side)
            auto addSpectrum = [&] (const float* x, int n, std::vector<double>* side)
            {
                std::fill (fftData.begin(), fftData.end(), 0.0f);
                std::copy (x, x + n, fftData.begin());
                window.multiplyWithWindowingTable (fftData.data(), (size_t) fftSize);
                fft.performFrequencyOnlyForwardTransform (fftData.data());

                for (size_t b = 0; b < power.size(); ++b)
                {
                    auto pw = (double) fftData[b] * fftData[b];
                    power[b] += pw;

                    if (side != nullptr)
                        (*side)[b] += pw;

                    auto hz = (double) b * reader.sampleRate / fftSize;

                    for (int k = 0; k < numBands; ++k)
                        if (hz >= bandCentres[k] / std::sqrt (2.0) && hz < bandCentres[k] * std::sqrt (2.0))
                        {
                            frameBands[(size_t) k] += pw;
                            break;
                        }
                }
            };

            // Clipping: flat peaks — at least 3 equal samples in a row
            // at the same magnitude; counted per magnitude, after reading only
            // those at the height of the maximum count (bass plateaus of quiet files
            // thus do not count). Only from -6 dBFS.
            std::map<float, std::pair<int, juce::int64>> flatRuns;   // magnitude -> (runs, samples)
            std::vector<float> lastAbs ((size_t) chans, -1.0f);
            std::vector<int> runLen ((size_t) chans, 0);
            float peakAbs = 0.0f;
            constexpr float flatFloor = 0.5f;

            auto endRun = [&] (int c)
            {
                if (runLen[(size_t) c] >= 3 && lastAbs[(size_t) c] >= flatFloor)
                {
                    auto& e = flatRuns[lastAbs[(size_t) c]];
                    ++e.first;
                    e.second += runLen[(size_t) c];
                }
            };

            std::vector<float> mid ((size_t) fftSize), sideSig ((size_t) fftSize);

            // Third-octave bands need a finer grid than the octaves: a third at
            // 50 Hz is 11.6 Hz wide, a bin of the 4096 FFT 10.8 Hz. A second
            // FFT over four blocks (16384 samples, 2.7 Hz at 44.1 kHz) on the
            // same signals (mid, side, further channels)
            constexpr int longOrder = 14, longSize = 1 << longOrder;
            juce::dsp::FFT longFft (longOrder);
            juce::dsp::WindowingFunction<float> longWindow (longSize, juce::dsp::WindowingFunction<float>::hann);
            std::vector<std::vector<float>> longSig ((size_t) chans, std::vector<float> ((size_t) longSize, 0.0f));
            std::vector<float> longData (2 * longSize);
            std::vector<double> longPower (longSize / 2 + 1, 0.0);
            int longFill = 0;

            auto flushLong = [&]
            {
                for (auto& s : longSig)
                {
                    std::fill (longData.begin(), longData.end(), 0.0f);
                    std::copy (s.begin(), s.begin() + longFill, longData.begin());
                    longWindow.multiplyWithWindowingTable (longData.data(), (size_t) longSize);
                    longFft.performFrequencyOnlyForwardTransform (longData.data());

                    for (size_t b = 0; b < longPower.size(); ++b)
                        longPower[b] += (double) longData[b] * longData[b];
                }

                longFill = 0;
            };

            for (juce::int64 pos = 0; pos < length; pos += fftSize)
            {
                if (pos % (64 * fftSize) == 0)
                    progress::at ((double) pos / (double) length);

                auto n = (int) juce::jmin ((juce::int64) fftSize, length - pos);
                buf.clear();
                reader.read (&buf, 0, n, start + pos, true, true);   // mono fills both channels
                meter.process (buf.getArrayOfReadPointers(), chans, n);
                frameBands.fill (0.0);
                const auto sumBefore = sumSq;

                for (int c = 0; c < chans; ++c)
                {
                    auto* d = buf.getReadPointer (c);

                    for (int i = 0; i < n; ++i)
                    {
                        const auto a = std::abs (d[i]);
                        peakAbs = juce::jmax (peakAbs, a);

                        if (a == lastAbs[(size_t) c])
                            ++runLen[(size_t) c];
                        else
                        {
                            endRun (c);
                            lastAbs[(size_t) c] = a;
                            runLen[(size_t) c] = 1;
                        }
                    }
                }

                // Power as mid + side (orthonormal, (L+R)/√2 and
                // (L-R)/√2) — same sum as L + R, a channel average would cancel
                // out-of-phase parts; the side gives the stereo width
                auto* l = buf.getReadPointer (0);
                auto* r = buf.getReadPointer (1);

                for (int i = 0; i < n; ++i)
                {
                    sumSq += (double) l[i] * l[i] + (double) r[i] * r[i];
                    sLL += (double) l[i] * l[i];
                    sRR += (double) r[i] * r[i];
                    sLR += (double) l[i] * r[i];
                    mid[(size_t) i] = (l[i] + r[i]) * juce::MathConstants<float>::sqrt2 * 0.5f;
                    sideSig[(size_t) i] = (l[i] - r[i]) * juce::MathConstants<float>::sqrt2 * 0.5f;
                }

                addSpectrum (mid.data(), n, nullptr);
                addSpectrum (sideSig.data(), n, &sidePower);

                for (int c = 2; c < chans; ++c)
                {
                    auto* d = buf.getReadPointer (c);

                    for (int i = 0; i < n; ++i)
                        sumSq += (double) d[i] * d[i];

                    addSpectrum (d, n, nullptr);
                }

                // Only the last block is shorter than fftSize, so the long
                // buffer never overflows
                std::copy (mid.begin(), mid.begin() + n, longSig[0].begin() + longFill);
                std::copy (sideSig.begin(), sideSig.begin() + n, longSig[1].begin() + longFill);

                for (int c = 2; c < chans; ++c)
                    std::copy (buf.getReadPointer (c), buf.getReadPointer (c) + n, longSig[(size_t) c].begin() + longFill);

                if ((longFill += n) == longSize)
                    flushLong();

                count += (juce::int64) n * chans;

                // Digital silence (pre- and post-roll) counts neither for the
                // noise floor nor for the dynamics of the bands
                if (sumSq > sumBefore)
                {
                    blockDb.push_back (10.0 * std::log10 ((sumSq - sumBefore) / ((double) n * chans)));
                    blockBands.push_back (frameBands);
                }
            }

            for (int c = 0; c < chans; ++c)
                endRun (c);

            if (longFill > 0)
                flushLong();

            meter.flush();
            auto rd = meter.getReadings();

            // Value at fraction q (0..1) of a list
            auto quantile = [] (std::vector<double> v, double q)
            {
                std::sort (v.begin(), v.end());
                return v[(size_t) juce::jlimit (0, (int) v.size() - 1, (int) std::floor (q * (double) (v.size() - 1) + 0.5))];
            };

            double total = 0.0, sideTotal = 0.0, allPower = 0.0;
            std::vector<double> bandPower (numBands, 0.0), bandSide (numBands, 0.0);

            for (size_t b = 1; b < power.size(); ++b)
            {
                auto hz = b * reader.sampleRate / fftSize;
                allPower += power[b];
                sideTotal += sidePower[b];

                for (int k = 0; k < numBands; ++k)
                    if (hz >= bandCentres[k] / std::sqrt (2.0) && hz < bandCentres[k] * std::sqrt (2.0))
                    {
                        bandPower[(size_t) k] += power[b];
                        bandSide[(size_t) k] += sidePower[b];
                        total += power[b];
                        break;
                    }
            }

            // Width = side relative to mid in dB (-100 = mono, 0 = side as
            // loud as mid, > 0 = mostly out of phase)
            auto widthOf = [] (double side, double all)
            {
                auto midP = all - side;
                return side <= 1.0e-12 || all <= 1.0e-12 ? -100.0
                       : midP <= 1.0e-12 ? 40.0 : juce::jlimit (-100.0, 40.0, round1 (10.0 * std::log10 (side / midP)));
            };

            // Bands from 0.9 * Nyquist do not count (at 32 kHz the
            // 16 kHz band would be at Nyquist) — also not in the total power
            auto measurable = [&] (int k) { return bandCentres[k] < 0.45 * reader.sampleRate; };

            for (int k = 0; k < numBands; ++k)
                if (! measurable (k))
                    total -= bandPower[(size_t) k];

            juce::Array<juce::var> bands;
            const auto rmsAll = count > 0 ? juce::Decibels::gainToDecibels (std::sqrt (sumSq / (double) count), -100.0) : -100.0;

            for (int k = 0; k < numBands; ++k)
            {
                auto o = new juce::DynamicObject();
                o->setProperty ("hz", bandCentres[k]);

                // Absolute level of the band (RMS share): db is relative to the
                // total power — a boost also raises the whole and
                // shows there only at ~60 % (field test 1d: "EQ has no effect")
                o->setProperty ("dbFs", ! measurable (k) || total <= 0.0 || bandPower[(size_t) k] <= 0.0 ? juce::var()
                                            : juce::var (round1 (rmsAll + 10.0 * std::log10 (bandPower[(size_t) k] / total))));
                o->setProperty ("db", ! measurable (k) ? juce::var()
                                    : total > 0.0 && bandPower[(size_t) k] > 0.0
                                          ? juce::var (round1 (10.0 * std::log10 (bandPower[(size_t) k] / total)))
                                          : juce::var (-100.0));
                o->setProperty ("widthDb", ! measurable (k) || bandPower[(size_t) k] <= 0.0 ? juce::var()
                                                : juce::var (widthOf (bandSide[(size_t) k], bandPower[(size_t) k])));

                // Dynamics of the band: how far its level varies from block to block
                // (93 ms) — distance of the loudest 5 % to the quietest 10 %
                // of the blocks in which the band sounds (down to 40 dB below its
                // loudest block). Compression makes the value smaller.
                juce::var range;

                // Only bands with notable energy (as in the comparison:
                // from -40 dB relative to the total power) — otherwise it measures leakage
                if (measurable (k) && blockBands.size() >= 4 && total > 0.0 && bandPower[(size_t) k] >= total * 1.0e-4)
                {
                    std::vector<double> lv;
                    double top = 0.0;

                    for (auto& fb : blockBands)
                        top = juce::jmax (top, fb[(size_t) k]);

                    for (auto& fb : blockBands)
                        if (top > 0.0 && fb[(size_t) k] >= top * 1.0e-4)
                            lv.push_back (10.0 * std::log10 (fb[(size_t) k]));

                    if (lv.size() >= 4)
                        range = round1 (quantile (lv, 0.95) - quantile (lv, 0.10));
                }

                o->setProperty ("rangeDb", range);
                bands.add (juce::var (o));
            }

            // Third-octave bands: same rules as the octaves (db relative to the
            // power of the measurable thirds, dbFs absolute, null from 0.9 * Nyquist)
            std::vector<double> thirdPower (numThirds, 0.0);
            double thirdTotal = 0.0;
            auto thirdMeasurable = [&] (int i) { return thirdCentres[i] < 0.45 * reader.sampleRate; };

            for (size_t b = 1; b < longPower.size(); ++b)
            {
                auto hz = (double) b * reader.sampleRate / longSize;
                auto i = (int) std::floor (3.0 * std::log2 (hz / 1000.0) + 16.5);

                if (i >= 0 && i < numThirds && thirdMeasurable (i))
                {
                    thirdPower[(size_t) i] += longPower[b];
                    thirdTotal += longPower[b];
                }
            }

            juce::Array<juce::var> thirdBands;

            for (int i = 0; i < numThirds; ++i)
            {
                auto o = new juce::DynamicObject();
                const auto p = thirdPower[(size_t) i];
                o->setProperty ("hz", thirdCentres[i]);
                o->setProperty ("dbFs", ! thirdMeasurable (i) || thirdTotal <= 0.0 || p <= 0.0 ? juce::var()
                                            : juce::var (round1 (rmsAll + 10.0 * std::log10 (p / thirdTotal))));
                o->setProperty ("db", ! thirdMeasurable (i) ? juce::var()
                                    : thirdTotal > 0.0 && p > 0.0 ? juce::var (round1 (10.0 * std::log10 (p / thirdTotal)))
                                                                  : juce::var (-100.0));
                thirdBands.add (juce::var (o));
            }

            // Overall dynamics: crest (peak over RMS), PLR (true peak over
            // integrated loudness — small = heavily limited/compressed) and
            // the noise floor (quietest tenth of the blocks without digital
            // silence: noise in pauses, otherwise the quietest spots)
            auto dynamics = new juce::DynamicObject();
            const auto rmsTotal = count > 0 ? juce::Decibels::gainToDecibels (std::sqrt (sumSq / (double) count), -100.0) : -100.0;
            dynamics->setProperty ("crestDb", rd.samplePeakDb <= -99.0 ? juce::var() : juce::var (round1 (rd.samplePeakDb - rmsTotal)));
            dynamics->setProperty ("plrDb", rd.integratedValid ? juce::var (round1 (rd.truePeakDb - rd.integratedLufs)) : juce::var());
            dynamics->setProperty ("floorDb", blockDb.empty() ? juce::var() : juce::var (round1 (juce::jmax (-100.0, quantile (blockDb, 0.10)))));

            // Clipping: runs of flat peaks at the height of the maximum (up to
            // 0.01 dB below)
            int clipRuns = 0;
            juce::int64 clipSamples = 0;

            for (auto& [level, e] : flatRuns)
                if (level >= peakAbs * 0.99885f)
                {
                    clipRuns += e.first;
                    clipSamples += e.second;
                }

            auto clipping = new juce::DynamicObject();
            clipping->setProperty ("runs", clipRuns);
            clipping->setProperty ("samples", (int) clipSamples);
            clipping->setProperty ("levelDb", clipRuns > 0 ? juce::var (round1 (juce::Decibels::gainToDecibels (peakAbs, -100.0f))) : juce::var());

            auto stereo = new juce::DynamicObject();
            stereo->setProperty ("correlation", sLL > 1.0e-12 && sRR > 1.0e-12
                                                    ? juce::var (std::round (sLR / std::sqrt (sLL * sRR) * 100.0) / 100.0)
                                                    : juce::var());
            stereo->setProperty ("widthDb", widthOf (sideTotal, allPower));
            stereo->setProperty ("mono", sideTotal <= 1.0e-9 * juce::jmax (1.0, allPower));

            auto rms = count > 0 ? juce::Decibels::gainToDecibels (std::sqrt (sumSq / (double) count), -100.0) : -100.0;
            auto r = resultObj (true, { { "lufs", rd.integratedValid ? juce::var (round1 (rd.integratedLufs)) : juce::var() },
                                        { "lra", rd.loudnessRangeValid ? juce::var (round1 (rd.loudnessRangeLu)) : juce::var() },
                                        { "maxShortTermLufs", rd.shortTermValid ? juce::var (round1 (rd.maxShortTermLufs)) : juce::var() },
                                        { "truePeakDb", round1 (rd.truePeakDb) },
                                        { "peakDb", round1 (rd.samplePeakDb) },
                                        { "rmsDb", round1 (rms) },
                                        { "duration", std::round ((double) length / reader.sampleRate * 1000.0) / 1000.0 }, // seconds, to the ms (one-shots)
                                        { "silent", rd.samplePeakDb <= -99.0 },
                                        { "dynamics", juce::var (dynamics) },
                                        { "clipping", juce::var (clipping) },
                                        { "stereo", juce::var (stereo) },
                                        { "bands", bands },
                                        { "thirdBands", thirdBands } });
            r.getDynamicObject()->removeProperty ("ok");
            return r;
        }

        using Limiters = std::vector<std::pair<juce::String, LimiterPlugin*>>;

        // renderMixRange resets their measurement
        Limiters limitersOf (te::Edit& edit)
        {
            Limiters lims;

            for (auto& id : moduleIds (edit))
                if (auto* mt = findModuleTrack (edit, id))
                    if (auto* l = dynamic_cast<LimiterPlugin*> (modulePlugin (*mt)))
                        lims.push_back ({ id, l });

            return lims;
        }

        // Limiters in the render (field tests 1e-1m: more gain brought hardly any
        // loudness, the gain reduction was not visible): per limiter in the
        // path the reduction (mean over the spots with signal, maximum) and
        // crest factor at its input, plus hints. Limiters that got
        // nothing in the render (bypassed, silent track) are missing.
        void limiterReport (te::Edit& edit, const Limiters& lims, juce::DynamicObject& out)
        {
            juce::Array<juce::var> list, hints;

            for (auto& [id, l] : lims)
            {
                const auto st = l->renderStats();

                if (st.inCount == 0)
                    continue;

                const auto grAvg = st.grCount > 0 ? st.grSumDb / (double) st.grCount : 0.0;
                const auto peakDb = juce::Decibels::gainToDecibels ((double) st.inPeak, -100.0);
                const auto crest = peakDb - juce::Decibels::gainToDecibels (std::sqrt (st.inSumSq / (double) st.inCount), -100.0);
                const auto release = (double) l->releaseParam->getCurrentValue();
                auto* mt = findModuleTrack (edit, id);
                const auto label = mt != nullptr ? moduleLabel (*mt) : juce::String();
                const auto who = label.isNotEmpty() ? label + " (" + id + ")" : id;

                auto* o = new juce::DynamicObject();
                o->setProperty ("plugin", id);

                if (label.isNotEmpty())
                    o->setProperty ("label", label);

                o->setProperty ("gainDb", round1 (l->gainParam->getCurrentValue()));
                o->setProperty ("ceilingDb", round1 (l->ceilingParam->getCurrentValue()));
                o->setProperty ("releaseMs", std::round (release));
                o->setProperty ("grAvgDb", round1 (grAvg));
                o->setProperty ("grMaxDb", round1 (st.grMaxDb));
                o->setProperty ("inputPeakDb", round1 (peakDb));
                o->setProperty ("inputCrestDb", round1 (crest));
                list.add (juce::var (o));

                if (grAvg >= 3.0)
                    hints.add ("limiter " + who + " reduces " + juce::String (round1 (grAvg)) + " dB on average (max "
                               + juce::String (round1 (st.grMaxDb)) + juce::String::fromUTF8 (" dB gain reduction) — more Gain mostly turns into gain reduction, not loudness")
                               + (release >= 50.0 && st.grMaxDb - grAvg >= 3.0 ? "; a shorter Release (now " + juce::String (juce::roundToInt (release)) + " ms) recovers faster between peaks"
                                                  : juce::String()));

                if (crest >= 15.0 && st.grMaxDb >= 3.0)
                    hints.add ("limiter " + who + ": input crest " + juce::String (round1 (crest))
                               + juce::String::fromUTF8 (" dB — a few sharp peaks set the gain reduction; tame them before the limiter "
                                                         "(Compressor with fast attack on the peaky track, analyze {track} dynamics.crestDb finds it) instead of more Gain"));
            }

            out.setProperty ("limiters", list);

            if (! hints.isEmpty())
                out.setProperty ("hints", hints);
        }

        // Stereo hint of a measurement: left and right out of phase (correlation
        // below 0) cancel when summed to mono — appended to hints
        void addStereoHints (juce::DynamicObject& m)
        {
            auto c = m.getProperty ("stereo").getProperty ("correlation", {});

            if (c.isVoid() || (double) c >= 0.0)
                return;

            auto hints = m.getProperty ("hints");

            if (! hints.isArray())
                hints = juce::Array<juce::var>();

            hints.append (juce::String ("left and right are out of phase (correlation ") + juce::String ((double) c)
                          + juce::String::fromUTF8 (") — they cancel when summed to mono; check the polarity of one side or a widener"));
            m.setProperty ("hints", hints);
        }

        // Range, limiters and stereo hint of a measured mix
        void finishMix (juce::DynamicObject& m, double start, double end, int track, const juce::DynamicObject& limiters)
        {
            m.setProperty ("start", start);
            m.setProperty ("end", end);

            if (track >= 0)
                m.setProperty ("track", track);   // the checked index

            for (auto& p : limiters.getProperties())
                m.setProperty (p.name, p.value);

            addStereoHints (m);
        }

        // Render and measure a mix range (song, section, start/end; track =
        // only this track with lanes, like a stem). Error text in err.
        // keep: the render stays on disk under this name (compareReference
        // reads it once more for the articulation instead of rendering again)
        juce::var analyzeMix (DawdContext& ctx, const juce::var& cmd, juce::String& err,
                              analysis::Features* features = nullptr, const juce::File* keep = nullptr)
        {
            auto tmp = uniqueTempFile ("dawd-analyze", ".wav");
            const juce::ScopeGuard removeTmp { [&] { tmp.deleteFile(); } };   // on all paths
            double start = 0.0, end = 0.0;
            int trackIndex = -1;
            if ((err = renderMixRange (ctx, cmd, tmp, start, end, trackIndex)).isNotEmpty())
                return {};

            std::unique_ptr<juce::AudioFormatReader> reader (
                ctx.engine->getAudioFileFormatManager().getWavFormat()->createReaderFor (new juce::FileInputStream (tmp), true));

            if (reader == nullptr)
            {
                err = "cannot read render";
                return {};
            }

            auto m = measureReader (*reader, 0, reader->lengthInSamples);

            if (features != nullptr)
                *features = analysis::computeFeatures (analysis::loadMono (*reader, 0, reader->lengthInSamples));

            reader.reset();   // release the file before removeTmp deletes it

            if (keep != nullptr)
                tmp.moveFileTo (*keep);

            juce::var limiters (new juce::DynamicObject());
            limiterReport (*ctx.edit, limitersOf (*ctx.edit), *limiters.getDynamicObject());
            finishMix (*m.getDynamicObject(), start, end, trackIndex, *limiters.getDynamicObject());
            return m;
        }

        juce::var diffOf (const juce::var& a, const juce::var& b)
        {
            return a.isVoid() || b.isVoid() ? juce::var() : juce::var (round1 ((double) a - (double) b));
        }

        // Articulation and register of one side for compareReference (field test
        // 1c: bands, stereo and pitch classes were "close", the reference played
        // legato with glides, the rebuild eighth-note staccato). Notes like
        // describeVoice: basic-pitch with contour, fragments of held notes
        // merged, overtones removed. Loading (articulationSource) needs the
        // message thread, the notes (articulationOf) run on any thread —
        // over a whole song in a job. Error text or "".
        juce::String articulationSource (DawdContext& ctx, const juce::var& spec, AnalysisSource& src)
        {
            src.want22k = src.wantStereo = true;
            src.wantMono = false;
            src.ml = true;   // basic-pitch: group A of the licence block
            return loadAnalysisSource (ctx, spec, src);
        }

        juce::String articulationOf (const AnalysisSource& src, juce::var& out, voice::Voice& v,
                                     const std::function<bool (double)>& progress = {})
        {
            juce::String err;
            transcription::Contour contour;
            auto notes = transcription::transcribe (src.audio22k, transcription::Options(), err, &contour, progress);

            if (err.isNotEmpty())
                return err;

            v = voice::describeVoice (notes, contour, src.stereo, AnalysisSource::stereoRate, voice::Grid());
            auto o = new juce::DynamicObject();
            out = juce::var (o);
            o->setProperty ("notes", (int) v.notes.size());

            if (v.notes.empty())
                return {};

            auto num = [] (double x, double step) { return std::isnan (x) ? juce::var() : juce::var (std::round (x / step) * step); };

            // Per note: length against the distance to the next onset (like
            // legato in describeVoice) — share tied (>= 0.9) and short (< 0.5)
            int bound = 0, detached = 0, counted = 0;
            std::vector<double> lens;

            for (size_t i = 0; i < v.notes.size(); ++i)
            {
                const auto& n = v.notes[i];
                lens.push_back (n.end - n.start);

                for (size_t j = i + 1; j < v.notes.size(); ++j)
                    if (v.notes[j].start > n.start + 0.05)
                    {
                        const double r = (n.end - n.start) / (v.notes[j].start - n.start);
                        bound += r >= 0.9 ? 1 : 0;
                        detached += r < 0.5 ? 1 : 0;
                        ++counted;
                        break;
                    }
            }

            std::sort (lens.begin(), lens.end());
            o->setProperty ("legato", num (v.legato, 0.01));
            o->setProperty ("legatoShare", counted > 0 ? num ((double) bound / counted, 0.01) : juce::var());
            o->setProperty ("staccatoShare", counted > 0 ? num ((double) detached / counted, 0.01) : juce::var());
            o->setProperty ("medianLengthSec", num (lens[lens.size() / 2], 0.001));
            o->setProperty ("glideShare", num (v.glideShare, 0.01));
            o->setProperty ("glideMs", num (v.glideMs, 1.0));
            o->setProperty ("vibratoShare", num (v.vibratoShare, 0.01));
            o->setProperty ("vibratoCents", num (v.vibratoCents, 1.0));
            o->setProperty ("vibratoHz", num (v.vibratoHz, 0.1));
            o->setProperty ("voices", num (v.voices, 0.1));

            // Pitches with octave, weighted by duration x level (like
            // meanPitch): share per octave (C to B) and the strongest notes
            std::map<int, double> byPitch;
            double total = 0.0;

            for (auto& n : v.notes)
            {
                const double w = (n.end - n.start) * std::pow (10.0, (std::isnan (n.velDb) ? 0.0 : n.velDb) / 20.0);
                byPitch[n.pitch] += w;
                total += w;
            }

            std::map<int, double> byOctave;

            for (auto& [p, w] : byPitch)
                byOctave[p / 12 - 1] += w;

            juce::Array<juce::var> octaves, top;

            for (auto& [oct, w] : byOctave)
                if (total > 0.0 && w / total >= 0.01)
                {
                    auto e = new juce::DynamicObject();
                    e->setProperty ("octave", "C" + juce::String (oct));
                    e->setProperty ("share", std::round (w / total * 100.0) / 100.0);
                    octaves.add (juce::var (e));
                }

            std::vector<std::pair<double, int>> order;

            for (auto& [p, w] : byPitch)
                order.push_back ({ w, p });

            std::sort (order.rbegin(), order.rend());

            for (size_t i = 0; i < order.size() && i < 8 && total > 0.0 && order[i].first / total >= 0.03; ++i)
            {
                auto e = new juce::DynamicObject();
                e->setProperty ("note", voice::noteName (order[i].second));
                e->setProperty ("share", std::round (order[i].first / total * 100.0) / 100.0);
                top.add (juce::var (e));
            }

            auto pitch = new juce::DynamicObject();
            pitch->setProperty ("lowest", voice::noteName (v.lowest));
            pitch->setProperty ("highest", voice::noteName (v.highest));
            pitch->setProperty ("mean", voice::noteName ((int) std::round (v.meanPitch)));
            pitch->setProperty ("meanMidi", std::round (v.meanPitch * 10.0) / 10.0);
            pitch->setProperty ("octaves", octaves);
            pitch->setProperty ("top", top);
            o->setProperty ("pitch", juce::var (pitch));
            return {};
        }

        // The reference rarely changes between calls: its notes from memory
        // (file, state, range) — the comparison over a whole song took ~2 min
        // (field test stil-1), the reference is usually the longer part.
        // Under a lock: the job thread writes it.
        struct CachedArticulation { juce::String key; juce::var out; voice::Voice v; };
        std::mutex refArticulationLock;
        std::vector<CachedArticulation> refArticulationCache;

        bool cachedReferenceArticulation (const juce::String& key, juce::var& out, voice::Voice& v)
        {
            const std::lock_guard<std::mutex> l (refArticulationLock);
            auto hit = std::find_if (refArticulationCache.begin(), refArticulationCache.end(),
                                     [&] (const CachedArticulation& c) { return c.key == key; });

            if (hit == refArticulationCache.end())
                return false;

            out = hit->out.clone();
            v = hit->v;
            return true;
        }

        void cacheReferenceArticulation (const juce::String& key, const juce::var& out, const voice::Voice& v)
        {
            const std::lock_guard<std::mutex> l (refArticulationLock);

            if (refArticulationCache.size() >= 4)
                refArticulationCache.erase (refArticulationCache.begin());

            refArticulationCache.push_back ({ key, out.clone(), v });
        }

        // Differences mix - reference of the articulation (diff.articulation)
        // and the hints for clear differences
        juce::var articulationDiff (const juce::var& ma, const juce::var& ra, const voice::Voice& mv, const voice::Voice& rv,
                                    juce::StringArray& hints)
        {
            auto ad = new juce::DynamicObject();
            auto delta = [&] (const char* key, double step)
            {
                auto a = ma.getProperty (key, {}), b = ra.getProperty (key, {});
                return a.isVoid() || b.isVoid() ? juce::var() : juce::var (std::round (((double) a - (double) b) / step) * step);
            };

            for (auto key : { "legato", "legatoShare", "staccatoShare", "glideShare", "vibratoShare" })
                ad->setProperty (juce::String (key) + "Delta", delta (key, 0.01));

            ad->setProperty ("medianLengthSecDelta", delta ("medianLengthSec", 0.001));
            const bool both = ! mv.notes.empty() && ! rv.notes.empty();

            if (both)
                ad->setProperty ("meanPitchDelta", std::round ((mv.meanPitch - rv.meanPitch) * 10.0) / 10.0);

            // Hints only for clear differences and enough notes
            if (both && mv.notes.size() >= 4 && rv.notes.size() >= 4)
            {
                auto f2 = [] (double x) { return juce::String (x, 2); };

                // Measured on known notes (4OSC, bass/line/chords, 2026-12-25): held to
                // the next note 0.89-1.0, 70 % of it at most 0.87, 50 % 0.60-0.69 with a
                // short release. A release of 200 ms adds about 0.25
                constexpr double tied = 0.88, separate = 0.7;

                if (rv.legato >= tied && mv.legato <= separate)
                    hints.add ("articulation: reference legato " + f2 (rv.legato) + ", mix detached " + f2 (mv.legato)
                               + juce::String::fromUTF8 (" — lengthen the notes to the next onset (audioToMidi legato: true; a mono/legato patch) or the release"));
                else if (rv.legato <= separate && mv.legato >= tied)
                    hints.add ("articulation: reference detached " + f2 (rv.legato) + ", mix legato " + f2 (mv.legato)
                               + juce::String::fromUTF8 (" — shorten the notes or the release"));

                if (rv.glideShare >= 0.25 && mv.glideShare < 0.1)
                    hints.add ("reference glides into " + juce::String (juce::roundToInt (rv.glideShare * 100.0)) + " % of its notes (~"
                               + juce::String (juce::roundToInt (std::isnan (rv.glideMs) ? 0.0 : rv.glideMs))
                               + juce::String::fromUTF8 (" ms), the mix does not — mono/legato with portamento, or pitch bends (audioToMidi bends: true)"));

                if (rv.vibratoShare >= 0.3 && mv.vibratoShare < 0.1)
                    hints.add ("reference has vibrato on " + juce::String (juce::roundToInt (rv.vibratoShare * 100.0))
                               + juce::String::fromUTF8 (" % of its notes, the mix none — an LFO on pitch or the mod wheel"));

                const double dp = mv.meanPitch - rv.meanPitch;

                if (std::abs (dp) >= 5.0)
                    hints.add ("mix sits " + juce::String (std::abs (dp), 1) + " semitones " + (dp < 0 ? "lower" : "higher")
                               + " than the reference (mean " + voice::noteName ((int) std::round (mv.meanPitch)) + " vs "
                               + voice::noteName ((int) std::round (rv.meanPitch)) + ")"
                               + (std::abs (std::abs (dp) - 12.0) <= 2.0 ? juce::String::fromUTF8 (" — about an octave") : juce::String()));
            }

            return juce::var (ad);
        }
    }

    // Analysis for agents (who do not hear): loudness per EBU R128, level,
    // spectral balance of the mix range. Read-only.
    juce::var opAnalyze (DawdContext& ctx, const juce::var& cmd)
    {
        // A file (stem, reference, sample) instead of the project — formerly
        // silently skipped, the result then applied to the project (field test 1b)
        if (cmd.hasProperty ("file"))
        {
            auto path = cmd.getProperty ("file", {}).toString();
            juce::File f (path);

            if (path.isEmpty() || ! f.existsAsFile())
                return resultObj (false, { { "error", "no such file: " + path } });

            if (cmd.hasProperty ("track") || cmd.hasProperty ("section"))
                return resultObj (false, { { "error", juce::String::fromUTF8 ("file analyses the file — track and section only apply to the project") } });

            auto src = std::make_shared<AnalysisSource>();
            auto& reader = src->reader;
            src->wantMono = false;   // measured from the reader, nothing to load
            reader.reset (ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (f));

            if (reader == nullptr)
                return resultObj (false, { { "error", "cannot read: " + f.getFileName() } });

            auto sr = reader->sampleRate;
            auto from = (double) cmd.getProperty ("start", 0.0);
            auto to = cmd.hasProperty ("end") ? (double) cmd.getProperty ("end", 0.0) : (double) reader->lengthInSamples / sr;

            if (from < 0.0 || to <= from || to * sr > (double) reader->lengthInSamples + 1.0)
                return resultObj (false, { { "error", "need 0 <= start < end within the file" } });

            src->file = f.getFullPathName();
            src->start = from;
            src->end = to;

            auto measure = [from, to, sr] (AnalysisSource& s)
            {
                auto m = measureReader (*s.reader, (juce::int64) (from * sr), (juce::int64) ((to - from) * sr));
                auto* o = m.getDynamicObject();
                o->setProperty ("ok", true);
                o->setProperty ("source", "file");
                o->setProperty ("file", s.file);
                o->setProperty ("start", from);
                o->setProperty ("end", to);
                addStereoHints (*o);
                return m;
            };

            if (! (bool) cmd.getProperty ("embed", false))
                return runAnalysis (ctx, "analyze", cmd, src, measure);

            auto m = measure (*src);

            // embed: CLAP vector and sound features as in the sample search
            // (for preset/sound catalogs, tools/profile_presets.py)
            // (licence block: like the sample search, not on blocked files)
            if (auto e = blockedFileError (ctx, f); e.isNotEmpty() || (e = embedSoundFile (ctx, f, from, to, *m.getDynamicObject())).isNotEmpty())
                return resultObj (false, { { "error", e } });

            return m;
        }

        // The project needs an edit; a file (above) does not — so the
        // analysis of a reference works even before the first song (flow UI without project)
        if (ctx.edit == nullptr)
            return resultObj (false, { { "error", "no edit" } });

        auto src = std::make_shared<AnalysisSource>();
        src->wantMono = false;

        if (auto err = openMix (ctx, cmd, *src); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        // The limiters measured during the render, in the edit that rendered
        auto limiters = std::make_shared<juce::var> (new juce::DynamicObject());
        src->onRendered = [limiters] (te::Edit& edit) { limiterReport (edit, limitersOf (edit), *limiters->getDynamicObject()); };

        return runAnalysis (ctx, "analyze", cmd, src, [limiters] (AnalysisSource& s)
        {
            auto m = measureReader (*s.reader, 0, s.numSamples);
            finishMix (*m.getDynamicObject(), s.start, s.end, s.track, *limiters->getDynamicObject());
            m.getDynamicObject()->setProperty ("ok", true);
            return m;
        });
    }

    // Comparison with a reference track (file: wav, aiff, flac, ogg, mp3):
    // both measured the same way, difference mix - reference and short hints.
    // The spectral balance is independent of loudness (bands relative to the
    // total power) — it compares the timbre. Read-only.
    juce::var opCompareReference (DawdContext& ctx, const juce::var& cmd)
    {
        auto refFile = juce::File (cmd.getProperty ("file", {}).toString());

        if (cmd.getProperty ("file", {}).toString().isEmpty() || ! refFile.existsAsFile())
            return resultObj (false, { { "error", "no such file: " + cmd.getProperty ("file", {}).toString() } });

        if (auto e = blockedFileError (ctx, refFile); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        std::unique_ptr<juce::AudioFormatReader> reader (
            ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (refFile));

        if (reader == nullptr)
            return resultObj (false, { { "error", "cannot read reference: " + refFile.getFileName() } });

        auto refStart = (juce::int64) ((double) cmd.getProperty ("referenceStart", 0.0) * reader->sampleRate);
        auto refEnd = cmd.hasProperty ("referenceEnd")
                          ? (juce::int64) ((double) cmd.getProperty ("referenceEnd", 0.0) * reader->sampleRate)
                          : reader->lengthInSamples;

        if (refStart < 0 || refEnd <= refStart || refEnd > reader->lengthInSamples)
            return resultObj (false, { { "error", "need 0 <= referenceStart < referenceEnd within the file" } });

        juce::String err;
        analysis::Features mixFeatures;
        // The render stays for the articulation (one render instead of two,
        // decision 2026-10-29)
        auto mixRender = uniqueTempFile ("dawd-compare", ".wav");
        const juce::ScopeGuard removeMixRender { [&] { mixRender.deleteFile(); } };
        auto mix = analyzeMix (ctx, cmd, err, &mixFeatures, &mixRender);

        if (err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        // Licence block: measure with a note; the articulation (basic-pitch)
        // does not run on blocked material
        const double mixStart = mix.getProperty ("start", 0.0), mixEnd = mix.getProperty ("end", 0.0);
        const int mixTrack = mix.getProperty ("track", -1);
        checkMixLicence (ctx, mixStart, mixEnd, mixTrack, false);
        const auto articulationBlocked = checkMixLicence (ctx, mixStart, mixEnd, mixTrack, true);

        // Comparing silence with the reference formerly silently gave -100 dB
        if ((bool) mix.getProperty ("silent", false))
            return resultObj (false, { { "error", "the project is silent in " + juce::String ((double) mix.getProperty ("start", 0.0), 2) + "-"
                                                       + juce::String ((double) mix.getProperty ("end", 0.0), 2)
                                                       + " s - nothing to compare (compareReference measures the project mix against 'file'; "
                                                         "build or unmute tracks, or pick start/end/section)" } });

        auto ref = measureReader (*reader, refStart, refEnd - refStart);

        auto diff = new juce::DynamicObject();

        for (auto key : { "lufs", "lra", "maxShortTermLufs", "truePeakDb", "peakDb", "rmsDb" })
            diff->setProperty (key, diffOf (mix.getProperty (key, {}), ref.getProperty (key, {})));

        juce::StringArray hints;
        auto hzName = [] (double hz) { return hz >= 1000.0 ? juce::String (hz / 1000.0) + " kHz" : juce::String (hz) + " Hz"; };

        // Difference per band (key "bands" or "thirdBands") — onBand (k, hz,
        // md, rd) for every band with notable energy on one side
        auto diffBands = [&] (const char* key, auto&& onBand)
        {
            juce::Array<juce::var> bandDiff;
            auto* mb = mix.getProperty (key, {}).getArray();
            auto* rb = ref.getProperty (key, {}).getArray();
            const int nb = mb != nullptr && rb != nullptr ? juce::jmin (mb->size(), rb->size()) : 0;
            auto bandDb = [] (juce::Array<juce::var>& bs, int k) { return bs.getReference (k).getProperty ("db", {}); };
            auto common = [&] (int k) { return ! bandDb (*mb, k).isVoid() && ! bandDb (*rb, k).isVoid(); };

            // If a band is missing on one side (above 0.9 * Nyquist), both
            // sides refer to the power of the shared bands
            auto commonOffset = [&] (juce::Array<juce::var>& bs)
            {
                double sum = 0.0;

                for (int k = 0; k < nb; ++k)
                    if (common (k))
                        sum += std::pow (10.0, (double) bandDb (bs, k) / 10.0);

                return sum > 0.0 ? 10.0 * std::log10 (sum) : 0.0;
            };

            double mOff = 0.0, rOff = 0.0;

            for (int k = 0; k < nb; ++k)
                if (bandDb (*mb, k).isVoid() != bandDb (*rb, k).isVoid())
                {
                    mOff = commonOffset (*mb);
                    rOff = commonOffset (*rb);
                    break;
                }

            for (int k = 0; k < nb; ++k)
            {
                auto hz = (double) mb->getReference (k).getProperty ("hz", 0.0);
                auto o = new juce::DynamicObject();
                o->setProperty ("hz", hz);
                o->setProperty ("db", juce::var());
                bandDiff.add (juce::var (o));

                if (! common (k))
                    continue;

                auto md = (double) bandDb (*mb, k) - mOff;
                auto rd = (double) bandDb (*rb, k) - rOff;

                // Only bands with notable energy on one side (> -40 dB
                // relative to the total power) — below that lies noise
                if (juce::jmax (md, rd) > -40.0)
                {
                    o->setProperty ("db", round1 (juce::jlimit (-40.0, 40.0, md - rd)));
                    onBand (k, hz, md, rd);
                }
            }

            return bandDiff;
        };

        auto bandDiff = diffBands ("bands", [&] (int, double hz, double md, double rd)
        {
            auto name = hzName (hz);

            if (md - rd <= -40.0)
                hints.add (name + ": missing in the mix (present in the reference)");
            else if (md - rd >= 40.0)
                hints.add (name + ": strong in the mix, not in the reference");
            else if (std::abs (md - rd) >= 3.0)
                hints.add (name + ": " + (md > rd ? "+" : "") + juce::String (round1 (md - rd)) + " dB vs reference (tonal balance)");
        });

        diff->setProperty ("bands", bandDiff);

        // Third-octaves: a hint only where the octave hides it — a narrow
        // resonance or hole (third 6 dB or more off, its octave band less than 3 dB)
        diff->setProperty ("thirdBands", diffBands ("thirdBands", [&] (int i, double hz, double md, double rd)
        {
            const auto od = bandDiff[i / 3].getProperty ("db", {});

            if (std::abs (md - rd) >= 6.0 && std::abs (md - rd) < 40.0 && (od.isVoid() || std::abs ((double) od) < 3.0))
                hints.add (hzName (hz) + " (third-octave): " + (md > rd ? "+" : "") + juce::String (round1 (md - rd))
                           + " dB vs reference, the octave band " + hzName (bandCentres[i / 3]) + " only "
                           + (od.isVoid() ? juce::String ("not measured") : (((double) od > 0 ? "+" : "") + juce::String ((double) od) + " dB"))
                           + juce::String::fromUTF8 (" — a narrow resonance or hole"));
        }));

        // Dynamics: overall and per band (rangeDb); clipping only as a hint
        auto md = mix.getProperty ("dynamics", {}), rdyn = ref.getProperty ("dynamics", {});
        auto dynDiff = new juce::DynamicObject();

        for (auto key : { "crestDb", "plrDb", "floorDb" })
            dynDiff->setProperty (key, diffOf (md.getProperty (key, {}), rdyn.getProperty (key, {})));

        diff->setProperty ("dynamics", juce::var (dynDiff));

        if (auto pd = dynDiff->getProperty ("plrDb"); ! pd.isVoid() && std::abs ((double) pd) >= 2.0)
            hints.add (juce::String ("mix is ") + ((double) pd < 0 ? "more" : "less") + " compressed/limited than the reference (PLR "
                       + juce::String ((double) md.getProperty ("plrDb", 0.0)) + " vs " + juce::String ((double) rdyn.getProperty ("plrDb", 0.0))
                       + " dB: true peak above loudness)");

        if (auto fd = dynDiff->getProperty ("floorDb"); ! fd.isVoid() && (double) fd >= 10.0)
            hints.add ("quietest moments of the mix are " + juce::String ((double) fd) + " dB louder than in the reference (floor "
                       + juce::String ((double) md.getProperty ("floorDb", 0.0)) + " vs " + juce::String ((double) rdyn.getProperty ("floorDb", 0.0))
                       + " dB: noise, a tail or a pad that never stops)");

        if (auto runs = (int) mix.getProperty ("clipping", {}).getProperty ("runs", 0); runs >= 3)
            hints.add ("mix clips: " + juce::String (runs) + " flat peaks at " + juce::String ((double) mix.getProperty ("clipping", {}).getProperty ("levelDb", 0.0))
                       + " dBFS (reference: " + juce::String ((int) ref.getProperty ("clipping", {}).getProperty ("runs", 0)) + ")");

        auto* mb = mix.getProperty ("bands", {}).getArray();
        auto* rb = ref.getProperty ("bands", {}).getArray();
        const int nb = mb != nullptr && rb != nullptr ? juce::jmin (mb->size(), rb->size()) : 0;

        for (int k = 0; k < nb; ++k)
        {
            auto mr = mb->getReference (k).getProperty ("rangeDb", {}), rr = rb->getReference (k).getProperty ("rangeDb", {});

            if (bandDiff.getReference (k).getProperty ("db", {}).isVoid() || mr.isVoid() || rr.isVoid())
                continue;

            auto rdk = round1 ((double) mr - (double) rr);
            bandDiff.getReference (k).getDynamicObject()->setProperty ("rangeDb", rdk);
            auto hz = (double) mb->getReference (k).getProperty ("hz", 0.0);

            if (std::abs (rdk) >= 6.0)
                hints.add ((hz >= 1000.0 ? juce::String (hz / 1000.0) + " kHz" : juce::String (hz) + " Hz") + ": level moves "
                           + (rdk < 0 ? "less" : "more") + " than in the reference (range " + juce::String ((double) mr) + " vs "
                           + juce::String ((double) rr) + " dB)" + (rdk < 0 ? juce::String::fromUTF8 (" — more compressed") : juce::String()));
        }

        // Stereo width: overall, correlation, per band (only where both have energy)
        auto ms = mix.getProperty ("stereo", {}), rs = ref.getProperty ("stereo", {});
        // Differences carry "Delta" in the name and the measured values of both
        // sides are next to them — field test 1d read diff.correlation 0.31
        // as correlation of the mix (that was 0.15, the reference -0.16)
        auto stereoDiff = new juce::DynamicObject();
        stereoDiff->setProperty ("widthDbDelta", diffOf (ms.getProperty ("widthDb", {}), rs.getProperty ("widthDb", {})));
        stereoDiff->setProperty ("correlationDelta", ms.getProperty ("correlation", {}).isVoid() || rs.getProperty ("correlation", {}).isVoid()
                                                     ? juce::var()
                                                     : juce::var (std::round (((double) ms.getProperty ("correlation", 0.0)
                                                                               - (double) rs.getProperty ("correlation", 0.0)) * 100.0) / 100.0));
        stereoDiff->setProperty ("mixCorrelation", ms.getProperty ("correlation", {}));
        stereoDiff->setProperty ("referenceCorrelation", rs.getProperty ("correlation", {}));
        diff->setProperty ("stereo", juce::var (stereoDiff));

        if ((bool) rs.getProperty ("mono", false) == false && (bool) ms.getProperty ("mono", false))
            hints.add ("mix is mono, the reference is stereo");
        else if (auto wd = stereoDiff->getProperty ("widthDbDelta"); ! wd.isVoid() && std::abs ((double) wd) >= 3.0)
            hints.add (juce::String ("mix is ") + ((double) wd < 0 ? "narrower" : "wider") + " than the reference (side/mid "
                       + juce::String ((double) wd) + " dB)");

        for (int k = 0; k < nb; ++k)
        {
            auto mw = mb->getReference (k).getProperty ("widthDb", {}), rw = rb->getReference (k).getProperty ("widthDb", {});

            if (bandDiff.getReference (k).getProperty ("db", {}).isVoid() || mw.isVoid() || rw.isVoid())
                continue;

            auto wdk = round1 ((double) mw - (double) rw);
            bandDiff.getReference (k).getDynamicObject()->setProperty ("widthDb", wdk);
            auto hz = (double) mb->getReference (k).getProperty ("hz", 0.0);

            if (std::abs (wdk) >= 6.0 && (double) rw > -60.0)
                hints.add ((hz >= 1000.0 ? juce::String (hz / 1000.0) + " kHz" : juce::String (hz) + " Hz") + ": "
                           + (wdk < 0 ? "narrower" : "wider") + " than the reference (" + juce::String (wdk) + " dB side/mid)");
        }

        // Harmony per bar: pitch class profile (chroma) of mix and reference,
        // both from their start in the bar grid of the project, as correlation
        // (-1..1, 1 = same pitch class weighting). More robust than chord names,
        // which flip between related chords with small mix changes.
        {
            auto refFeatures = analysis::computeFeatures (analysis::loadMono (*reader, refStart, refEnd - refStart));
            const auto mixStart = (double) mix.getProperty ("start", 0.0);
            const int beatsPerBar = juce::jmax (1, ctx.edit->tempoSequence.getTimeSigAt (te::TimePosition::fromSeconds (mixStart)).numerator.get());
            const auto bar = beatsToSeconds (*ctx.edit, mixStart, (double) beatsPerBar);
            const auto span = juce::jmin (mixFeatures.duration, refFeatures.duration);

            // downbeat: first downbeat in seconds from the start (both sides
            // the same) — otherwise the bar windows cut across the bars
            const auto off = juce::jlimit (0.0, juce::jmax (0.0, span - 0.1), (double) cmd.getProperty ("downbeat", 0.0));

            // The three strongest pitch classes of a profile as text ("A F C")
            auto topNotes = [] (const std::array<double, 12>& p)
            {
                std::array<int, 12> order {};
                std::iota (order.begin(), order.end(), 0);
                std::sort (order.begin(), order.end(), [&p] (int a, int b) { return p[(size_t) a] > p[(size_t) b]; });
                juce::StringArray out;

                for (int i = 0; i < 3 && p[(size_t) order[(size_t) i]] > 0.25 * p[(size_t) order[0]]; ++i)
                    out.add (analysis::pitchName (order[(size_t) i], false));

                return out.joinIntoString (" ");
            };

            auto profile = [] (const analysis::Features& f, double from, double to, double& energy)
            {
                std::array<double, 12> p {};
                energy = 0.0;

                if (f.chromaFps <= 0.0)
                    return p;

                for (auto i = (size_t) std::max (0.0, std::floor (from * f.chromaFps)); i < f.chroma.size() && (double) i / f.chromaFps < to; ++i)
                {
                    for (int k = 0; k < 12; ++k)
                        p[(size_t) k] += f.chroma[i][(size_t) k] * f.chromaEnergy[i];

                    energy += f.chromaEnergy[i];
                }

                return p;
            };

            auto correlation = [] (const std::array<double, 12>& a, const std::array<double, 12>& b)
            {
                double ma = 0.0, mb2 = 0.0;

                for (int k = 0; k < 12; ++k) { ma += a[(size_t) k] / 12.0; mb2 += b[(size_t) k] / 12.0; }

                double num = 0.0, da = 0.0, db = 0.0;

                for (int k = 0; k < 12; ++k)
                {
                    num += (a[(size_t) k] - ma) * (b[(size_t) k] - mb2);
                    da += (a[(size_t) k] - ma) * (a[(size_t) k] - ma);
                    db += (b[(size_t) k] - mb2) * (b[(size_t) k] - mb2);
                }

                return da > 1.0e-12 && db > 1.0e-12 ? num / std::sqrt (da * db) : 0.0;
            };

            // Without pitch (drum stem) a harmony similarity is noise
            // (field test 1d) — leave it out and say why
            const auto refKey = analysis::detectKey (refFeatures, {});
            const bool tonal = refKey.valid && refKey.confidence >= 0.3;

            if (! tonal)
                hints.add (juce::String::fromUTF8 ("reference has no clear pitch content (drums?) — harmony not compared"));

            if (tonal && bar > 0.05 && span - off >= bar * 0.9)
            {
                juce::Array<juce::var> bars;
                juce::StringArray weak;
                double sum = 0.0;
                int counted = 0;
                double mixMaxE = 0.0, refMaxE = 0.0;
                const int numBars = (int) std::floor ((span - off) / bar + 0.1);
                std::vector<std::array<double, 12>> mp ((size_t) numBars), rp ((size_t) numBars);
                std::vector<double> me ((size_t) numBars), re ((size_t) numBars);

                for (int b = 0; b < numBars; ++b)
                {
                    mp[(size_t) b] = profile (mixFeatures, off + b * bar, off + (b + 1) * bar, me[(size_t) b]);
                    rp[(size_t) b] = profile (refFeatures, off + b * bar, off + (b + 1) * bar, re[(size_t) b]);
                    mixMaxE = juce::jmax (mixMaxE, me[(size_t) b]);
                    refMaxE = juce::jmax (refMaxE, re[(size_t) b]);
                }

                for (int b = 0; b < numBars; ++b)
                {
                    // Almost silent bars do not count
                    if (me[(size_t) b] < 0.05 * mixMaxE || re[(size_t) b] < 0.05 * refMaxE)
                    {
                        bars.add (resultObj (true, { { "bar", b + 1 }, { "similarity", juce::var() } }));
                        continue;
                    }

                    auto c = std::round (correlation (mp[(size_t) b], rp[(size_t) b]) * 100.0) / 100.0;
                    bars.add (resultObj (true, { { "bar", b + 1 }, { "similarity", c } }));

                    // On deviation the strongest pitch classes of both sides —
                    // "D F# A against D F A" says more than 0.24
                    if (c < 0.7)
                    {
                        bars.getReference (bars.size() - 1).getDynamicObject()->setProperty ("mixNotes", topNotes (mp[(size_t) b]));
                        bars.getReference (bars.size() - 1).getDynamicObject()->setProperty ("refNotes", topNotes (rp[(size_t) b]));
                    }
                    sum += c;
                    ++counted;

                    if (c < 0.5)
                        weak.add (juce::String (b + 1));
                }

                for (auto& bv : bars)
                    bv.getDynamicObject()->removeProperty ("ok");

                auto harmony = new juce::DynamicObject();
                harmony->setProperty ("barSeconds", std::round (bar * 1000.0) / 1000.0);
                harmony->setProperty ("downbeat", off);
                harmony->setProperty ("similarity", counted > 0 ? juce::var (std::round (sum / counted * 100.0) / 100.0) : juce::var());
                harmony->setProperty ("bars", bars);
                diff->setProperty ("harmony", juce::var (harmony));

                if (! weak.isEmpty())
                    hints.add ("harmony differs in bar" + juce::String (weak.size() > 1 ? "s " : " ") + weak.joinIntoString (", ")
                               + " (pitch-class similarity < 0.5)");
            }
        }

        // Articulation and register of both sides (notes from basic-pitch); not
        // without ONNX Runtime/model. By default only up to 60 s of comparison (a
        // part, a stem): it costs ~0.11 s per second, a whole song while
        // mastering would be ~3.5 times slower (measured 2026-10-27). Longer
        // only with articulation: true, and then as a job — over a whole song it
        // took 13-27 s and blocked the API that long (field test 3)
        const double span = (double) mix.getProperty ("end", 0.0) - (double) mix.getProperty ("start", 0.0);
        const bool articulation = (bool) cmd.getProperty ("articulation", span <= 60.0);
        juce::String articulationJob;

        if (! cmd.hasProperty ("articulation") && ! articulation)
            hints.add (juce::String::fromUTF8 ("articulation not compared (longer than 60 s) — articulation: true runs it as a job, or a shorter part"));

        if (articulation && articulationBlocked.isNotEmpty())
            hints.add ("articulation not compared - " + articulationBlocked);
        else if (articulation && transcription::available().isEmpty())
        {
            auto mixSpec = new juce::DynamicObject();
            mixSpec->setProperty ("file", mixRender.getFullPathName());

            auto refSpec = new juce::DynamicObject();
            refSpec->setProperty ("file", refFile.getFullPathName());
            refSpec->setProperty ("start", (double) refStart / reader->sampleRate);
            refSpec->setProperty ("end", (double) refEnd / reader->sampleRate);

            const auto refKey = refFile.getFullPathName() + "|" + juce::String (refFile.getLastModificationTime().toMilliseconds())
                              + "|" + juce::String (refFile.getSize()) + "|" + juce::String (refStart) + "|" + juce::String (refEnd);

            // Audio of both sides now (message thread; the mix render is
            // deleted at the end of the op), the notes later
            auto mixSrc = std::make_shared<AnalysisSource>();
            auto refSrc = std::make_shared<AnalysisSource>();
            juce::var ra;
            voice::Voice rv;
            const bool refCached = cachedReferenceArticulation (refKey, ra, rv);

            if (auto e = articulationSource (ctx, juce::var (mixSpec), *mixSrc); e.isNotEmpty())
                return resultObj (false, { { "error", "articulation (mix): " + e } });

            if (! refCached)
            {
                if (auto e = articulationSource (ctx, juce::var (refSpec), *refSrc); e.isNotEmpty())
                    return resultObj (false, { { "error", "articulation (reference): " + e } });
            }

            // Notes of both sides: mix first, then the reference (or its
            // cache); result like the inline fields plus the hints
            auto compute = [mixSrc, refSrc, refCached, refKey, ra, rv] (Job* job, juce::var& result) mutable -> juce::String
            {
                juce::var ma;
                voice::Voice mv;

                // Share of the job a side takes; false = cancelled
                auto part = [job] (double from, double to) -> std::function<bool (double)>
                {
                    if (job == nullptr)
                        return {};

                    return [job, from, to] (double p) { job->progress = from + (to - from) * p; return ! job->cancel.load(); };
                };

                if (auto e = articulationOf (*mixSrc, ma, mv, part (0.0, refCached ? 0.95 : 0.48)); e.isNotEmpty())
                    return e == "cancelled" ? e : "articulation (mix): " + e;

                mixSrc.reset();

                if (! refCached)
                {
                    if (auto e = articulationOf (*refSrc, ra, rv, part (0.48, 0.95)); e.isNotEmpty())
                        return e == "cancelled" ? e : "articulation (reference): " + e;

                    cacheReferenceArticulation (refKey, ra, rv);
                }

                juce::StringArray h;
                auto ad = articulationDiff (ma, ra, mv, rv, h);
                juce::Array<juce::var> hl;

                for (auto& s : h)
                    hl.add (s);

                auto side = [] (const juce::var& a)
                {
                    auto o = new juce::DynamicObject();
                    o->setProperty ("articulation", a);
                    return juce::var (o);
                };

                auto r = new juce::DynamicObject();
                r->setProperty ("mix", side (ma));
                r->setProperty ("reference", side (ra));
                r->setProperty ("diff", side (ad));
                r->setProperty ("hints", hl);
                result = juce::var (r);
                return {};
            };

            if (span > 60.0)
            {
                auto job = ctx.jobs->create ("compareReference");
                articulationJob = job->id;
                hints.add ("articulation runs as job " + job->id + juce::String::fromUTF8 (" (longer than 60 s) — jobStatus {job: \"")
                           + job->id + "\", wait: 60} gives mix/reference/diff.articulation and its hints");

                ctx.jobs->pool.addJob (std::function<juce::ThreadPoolJob::JobStatus()> ([job, compute]() mutable
                {
                    juce::var result;
                    auto err = compute (job.get(), result);

                    {
                        const std::lock_guard<std::mutex> l (job->lock);
                        job->error = err;
                        job->result = result;
                    }

                    job->progress = 1.0;
                    job->done = true;
                    return juce::ThreadPoolJob::jobHasFinished;
                }));
            }
            else
            {
                juce::var res;

                if (auto e = compute (nullptr, res); e.isNotEmpty())
                    return resultObj (false, { { "error", e } });

                mix.getDynamicObject()->setProperty ("articulation", res.getProperty ("mix", {}).getProperty ("articulation", {}));
                ref.getDynamicObject()->setProperty ("articulation", res.getProperty ("reference", {}).getProperty ("articulation", {}));
                diff->setProperty ("articulation", res.getProperty ("diff", {}).getProperty ("articulation", {}));

                for (auto& h : *res.getProperty ("hints", {}).getArray())
                    hints.add (h.toString());
            }
        }

        // Hints in words — the numbers are in diff
        auto ld = diffOf (mix.getProperty ("lufs", {}), ref.getProperty ("lufs", {}));

        if (! ld.isVoid() && std::abs ((double) ld) >= 1.0)
            hints.insert (0, juce::String ("mix is ") + juce::String (std::abs ((double) ld)) + " LU "
                                 + ((double) ld < 0 ? "quieter" : "louder") + " than the reference");

        auto td = (double) mix.getProperty ("truePeakDb", -100.0);

        if (td > -1.0)
            hints.add ("mix true peak " + juce::String (td) + " dBTP is above -1 dBTP");

        auto lr = diffOf (mix.getProperty ("lra", {}), ref.getProperty ("lra", {}));

        if (! lr.isVoid() && std::abs ((double) lr) >= 3.0)
            hints.add (juce::String ("mix is ") + ((double) lr < 0 ? "less" : "more") + " dynamic (LRA "
                       + juce::String ((double) lr) + " LU vs reference)");

        // Limiter hints of the mix (analyzeMix) belong to the hints
        if (auto* mh = mix.getProperty ("hints", {}).getArray())
            for (auto& h : *mh)
                hints.add (h.toString());

        mix.getDynamicObject()->removeProperty ("hints");
        juce::Array<juce::var> hintList;

        for (auto& h : hints)
            hintList.add (h);

        ref.getDynamicObject()->setProperty ("file", refFile.getFullPathName());
        auto res = resultObj (true, { { "mix", mix }, { "reference", ref }, { "diff", juce::var (diff) }, { "hints", hintList } });

        if (articulationJob.isNotEmpty())
            res.getDynamicObject()->setProperty ("articulationJob", articulationJob);

        return res;
    }

    juce::var opPeak (DawdContext& ctx, const juce::var&)
    {
        auto& edit = *ctx.edit;
        juce::BigInteger tracks;
        tracks.setRange (0, (int) te::getAllTracks (edit).size(), true);

        // Release the device first, then solo off — otherwise the mix without solo
        // would be audible briefly (measureStatistics releases it itself only after that)
        const te::Edit::ScopedRenderStatus srs (edit, true);
        const ScopedListeningOff noListening (ctx, edit);
        auto stats = te::Renderer::measureStatistics ("peak", edit, { 0_tp, edit.getLength() }, tracks, 512);
        return resultObj (true, { { "peak", stats.peak }, { "average", stats.average },
                                  { "audioDuration", stats.audioDuration } });
    }

    juce::var opDump (DawdContext& ctx, const juce::var&)
    {
        auto xml = ctx.edit->state.createXml()->toString();
        return resultObj (true, { { "xml", xml } });
    }

    namespace
    {
        // Built-in modules without plugin scan: name (as listPlugins reports it),
        // Tracktion type (uid), class
        struct Builtin { const char* name; const char* type; const char* cls; const char* kit = nullptr; };

        const Builtin builtins[] = {
            { "4OSC",          te::FourOscPlugin::xmlTypeName,      "instrument" },
            { "Sampler",       te::SamplerPlugin::xmlTypeName,      "instrument" },
            { "Drum Kit",      te::SamplerPlugin::xmlTypeName,      "instrument", "basic" },
            { "External MIDI", ExternalMidiPlugin::xmlTypeName,     "instrument" },
            { "Rung",          RungPlugin::xmlTypeName,             "instrument" },
            { "Trellis",       TrellisPlugin::xmlTypeName,          "instrument" },
            { "Scree",         ScreePlugin::xmlTypeName,            "instrument" },
            { "Tracery",       TraceryPlugin::xmlTypeName,          "instrument" },
            { "Filigree",      FiligreePlugin::xmlTypeName,         "instrument" },
            { "Clatter",       ClatterPlugin::xmlTypeName,          "instrument" },
            { "Marquetry",     MarquetryPlugin::xmlTypeName,        "instrument" },
            { "Sinew",         SinewPlugin::xmlTypeName,            "instrument" },
            { "Pergola",       PergolaPlugin::xmlTypeName,          "instrument" },
            { "MIDI Modifier", te::MidiModifierPlugin::xmlTypeName, "midiFx" },
            { "Reverb",        te::ReverbPlugin::xmlTypeName,       "audioFx" },
            { "Delay",         te::DelayPlugin::xmlTypeName,        "audioFx" },
            { "Chorus",        te::ChorusPlugin::xmlTypeName,       "audioFx" },
            { "Compressor",    te::CompressorPlugin::xmlTypeName,   "audioFx" },
            { "Girder",        GirderPlugin::xmlTypeName,           "audioFx" },
            { "Hit Shaper",    HitShaperPlugin::xmlTypeName,        "audioFx" },
            { "Hearth",        HearthPlugin::xmlTypeName,           "audioFx" },
            { "Limiter",       LimiterPlugin::xmlTypeName,          "audioFx" },
            { "Saturator",     SaturatorPlugin::xmlTypeName,        "audioFx" },
            { "Ember",         EmberPlugin::xmlTypeName,            "audioFx" },
            { "Tone Drive",    ToneDrivePlugin::xmlTypeName,        "audioFx" },
            { "Crest Clipper", CrestClipperPlugin::xmlTypeName,     "audioFx" },
            { "Gravel",        GravelPlugin::xmlTypeName,           "audioFx" },
            { "Furnace",       FurnacePlugin::xmlTypeName,          "audioFx" },
            { "Blast Furnace", BlastFurnacePlugin::xmlTypeName,     "audioFx" },
            { "Ripple",        RipplePlugin::xmlTypeName,           "audioFx" },
            { "Sway",          SwayPlugin::xmlTypeName,             "audioFx" },
            { "Prowl",         ProwlPlugin::xmlTypeName,            "audioFx" },
            { "Twin Prowl",    TwinProwlPlugin::xmlTypeName,        "audioFx" },
            { "Eddy",          EddyPlugin::xmlTypeName,             "audioFx" },
            { "Clangor",       ClangorPlugin::xmlTypeName,          "audioFx" },
            { "Flank",         FlankPlugin::xmlTypeName,            "audioFx" },
            { "Guise",         GuisePlugin::xmlTypeName,            "audioFx" },
            { "Split Flank",   SplitFlankPlugin::xmlTypeName,       "audioFx" },
            { "Relay",         RelayPlugin::xmlTypeName,            "audioFx" },
            { "Oxbow",         OxbowPlugin::xmlTypeName,            "audioFx" },
            { "Skein",         SkeinPlugin::xmlTypeName,            "audioFx" },
            { "Encore",        EncorePlugin::xmlTypeName,           "audioFx" },
            { "Refrain",       RefrainPlugin::xmlTypeName,          "audioFx" },
            { "Sheen",         SheenPlugin::xmlTypeName,            "audioFx" },
            { "Broadsheet",    BroadsheetPlugin::xmlTypeName,       "audioFx" },
            { "Rotunda",       RotundaPlugin::xmlTypeName,          "audioFx" },
            { "Shard",         ShardPlugin::xmlTypeName,            "audioFx" },
            { "Stairwell",     StairwellPlugin::xmlTypeName,        "audioFx" },
            { "Equaliser",     te::EqualiserPlugin::xmlTypeName,    "audioFx" },
            { "Low Pass",      te::LowPassPlugin::xmlTypeName,      "audioFx" },
            { "Phaser",        te::PhaserPlugin::xmlTypeName,       "audioFx" },
            { "Pitch Shifter", te::PitchShiftPlugin::xmlTypeName,   "audioFx" },
            { "Layer Sum",     LayerSumPlugin::xmlTypeName,         "audioFx" },   // of addLayer, for recipes; not listed
        };

        // Resolve a module by id and get its plugin
        te::Plugin* pluginFor (DawdContext& ctx, const juce::var& cmd, juce::String& id)
        {
            id = cmd.getProperty ("plugin", {}).toString();

            if (auto* m = findModuleTrack (*ctx.edit, id))
                return modulePlugin (*m);

            return findClipPlugin (*ctx.edit, id);   // plugin at a clip ("c3", ClipChain.h)
        }

        // Check the edge changes of a splice first, then execute them —
        // an error leaves the routing unchanged
        juce::String checkClass (const juce::String& out, const juce::String& in, const juce::String& to)
        {
            if (out == "midi" && in == "audio")
                return to == "main" ? "midi cannot reach main" : "midi needs an instrument or midi fx";

            if (out == "audio" && in == "midi")
                return "audio cannot enter a midi plugin";

            return {};
        }

        struct SplicePlan
        {
            juce::String error, trackId, at, after, before;
            juce::StringArray dropFrom, dropTo, linkIn, linkOut;
            std::map<juce::String, double> inLevel, outLevel;   // levels of the replaced edges

            // Post-fader sends that move to the new chain end (from -> to
            // becomes new -> to, level and kind stay)
            struct Move { juce::String from, to; double level; bool send; };
            std::vector<Move> moveSends;

            // at: chain — the whole new chain of a track or group for
            // setNodeChain, an empty entry stands for the new module
            juce::String chainNode;
            juce::StringArray chain;
        };

        // at: chain — what the + of a chain row does: the end of the own chain of
        // a track or group, like setChain (shared modules behind it and sends stay);
        // a MIDI effect goes behind the last MIDI node, in front of the instrument
        void planChain (te::Edit& edit, SplicePlan& plan, const juce::String& nodeId, const juce::String& cls)
        {
            juce::StringArray complex, sends;
            auto chain = ownChainOf (edit, nodeId, complex, sends);

            if (! complex.isEmpty())
                { plan.error = "the chain is complex (" + complex.joinIntoString (", ") + juce::String::fromUTF8 (") — use after: <node id or name>"); return; }

            auto from = nodeId;

            for (auto& id : chain)
            {
                if (classOutput (cls) == "midi" && findRouteNode (edit, id).out != "midi")
                    break;

                from = id;
            }

            auto src = findRouteNode (edit, from);

            if (auto err = checkClass (src.out, classInput (cls), {}); err.isNotEmpty())
                { plan.error = err; return; }

            if (classOutput (cls) == "midi")
            {
                for (auto& to : targetsOf (edit, src))
                {
                    plan.dropFrom.add (from); plan.dropTo.add (to);
                    plan.linkOut.add (to);
                    plan.outLevel[to] = edgeLevel (edit, from, to);
                }

                plan.linkIn.add (from);
                return;
            }

            plan.chainNode = nodeId;
            plan.chain = chain;
            plan.chain.add ({});
        }

        // Check a splice up front (track + at): which edges go away, which
        // are created — an error leaves the routing unchanged
        SplicePlan planSplice (te::Edit& edit, const juce::var& cmd, const juce::String& cls)
        {
            SplicePlan plan;
            auto at = cmd.getProperty ("at", {}).toString();

            // at: "after" with after means after alone; track without at the
            // end of the chain (field test remix-1: both were an error)
            if (at == "after" && cmd.hasProperty ("after"))
                at = {};
            else if (at == "after")
                { plan.error = "at: 'after' needs after: <node id or name>"; return plan; }

            if (at.isEmpty() && cmd.hasProperty ("track") && ! cmd.hasProperty ("after"))
                at = "end";

            plan.at = at;

            // Directly behind a module (or a track): the new module
            // takes over its targets with their levels — into the middle of a chain in
            // one command instead of disconnect/connect/connect
            if (cmd.hasProperty ("after"))
            {
                if (cmd.hasProperty ("track") || at.isNotEmpty())
                    { plan.error = juce::String::fromUTF8 ("after replaces track/at — use one"); return plan; }

                auto fromId = cmd.getProperty ("after", {}).toString();
                auto src = findRouteNode (edit, fromId);

                if (src.error.isNotEmpty() || src.kind == "main")
                    { plan.error = src.error.isNotEmpty() ? src.error : juce::String ("nothing comes after main"); return plan; }

                if (auto err = checkClass (src.out, classInput (cls), {}); err.isNotEmpty())
                    { plan.error = err; return plan; }

                for (auto& to : targetsOf (edit, src))
                {
                    if (auto err = checkClass (classOutput (cls), findRouteNode (edit, to).in, to); err.isNotEmpty())
                        { plan.error = err; return plan; }

                    plan.dropFrom.add (fromId); plan.dropTo.add (to);
                    plan.linkOut.add (to);
                    plan.outLevel[to] = edgeLevel (edit, fromId, to);
                }

                plan.linkIn.add (fromId);
                plan.after = fromId;
                return plan;
            }

            if (cmd.hasProperty ("before") && at != "master")
                { plan.error = "before needs at: master"; return plan; }

            if (cmd.hasProperty ("group"))
            {
                auto group = cmd.getProperty ("group", {}).toString();

                if (at != "chain" || cmd.hasProperty ("track"))
                    plan.error = "group needs at: chain and no track";
                else if (findGroupTrack (edit, group) == nullptr)
                    plan.error = "no such group: " + group;
                else
                    planChain (edit, plan, group, cls);

                return plan;
            }

            // Sum chain: all paths to main run through the new module
            // (levels of the edges stay), it goes to main itself; with
            // before in front of a module of the chain (field test 1l: otherwise always
            // behind the limiter)
            if (at == "master")
            {
                if (classInput (cls) != "audio" || classOutput (cls) != "audio")
                    { plan.error = "at master needs an audio effect"; return plan; }

                if (cmd.hasProperty ("before"))
                {
                    auto before = cmd.getProperty ("before", {}).toString();

                    if (findModuleTrack (edit, before) == nullptr)
                        { plan.error = "no such plugin: " + before; return plan; }

                    if (! isMasterModule (edit, before))
                        { plan.error = "before must be a module of the master chain: " + before; return plan; }

                    for (auto& [from, to] : routingEdges (edit))
                        if (to == before)
                        {
                            plan.dropFrom.add (from); plan.dropTo.add (before);
                            plan.linkIn.add (from);
                            plan.inLevel[from] = edgeLevel (edit, from, before);
                        }

                    plan.linkOut.add (before);
                    plan.before = before;
                    return plan;
                }

                for (auto& [from, to] : routingEdges (edit))
                    if (to == "main")
                    {
                        plan.dropFrom.add (from); plan.dropTo.add ("main");
                        plan.linkIn.add (from);
                        plan.inLevel[from] = edgeLevel (edit, from, "main");
                    }

                plan.linkOut.add ("main");
                return plan;
            }

            if (cmd.hasProperty ("track") || at.isNotEmpty())
            {
                if (at != "start" && at != "end" && at != "chain")
                    { plan.error = "at must be start, end or master"; return plan; }

                auto tracks = userTracks (edit);
                auto ti = (int) (double) cmd.getProperty ("track", -1.0);

                if (ti < 0 || ti >= tracks.size())
                    { plan.error = "no such track"; return plan; }

                // A lane means its group
                if (auto* g = laneGroupOf (*tracks[ti]))
                    ti = tracks.indexOf (g);

                plan.trackId = "t" + juce::String (ti);
                auto src = findRouteNode (edit, plan.trackId);

                if (at == "chain")
                {
                    planChain (edit, plan, plan.trackId, cls);
                    return plan;
                }

                if (at == "start")
                {
                    // Audio effect on a MIDI track: at the start of the
                    // audio part, i.e. directly behind its instrument
                    auto fromId = plan.trackId;

                    if (src.out == "midi" && classInput (cls) == "audio")
                    {
                        juce::String inst;

                        if (faderTrackOf (edit, *tracks[ti], nullptr, &inst) == nullptr || inst.isEmpty())
                            { plan.error = juce::String::fromUTF8 ("MIDI track has no instrument yet — add one first (pickInstrument), then the effect goes behind it"); return plan; }

                        if (auto stack = layerStackOf (edit, plan.trackId))
                            inst = stack->sum;   // behind all layers, not in the first one

                        fromId = inst;
                        src = findRouteNode (edit, inst);
                    }

                    if (auto err = checkClass (src.out, classInput (cls), {}); err.isNotEmpty())
                        { plan.error = err; return plan; }

                    for (auto& to : targetsOf (edit, src))
                    {
                        if (auto err = checkClass (classOutput (cls), findRouteNode (edit, to).in, to); err.isNotEmpty())
                            { plan.error = err; return plan; }

                        plan.dropFrom.add (fromId); plan.dropTo.add (to);
                        plan.linkOut.add (to);
                        plan.outLevel[to] = edgeLevel (edit, fromId, to);
                    }

                    plan.linkIn.add (fromId);
                }
                else
                {
                    // All nodes on the paths of the track — the master chain
                    // belongs to all tracks and counts like main, otherwise
                    // a track effect lands behind the master limiter; likewise a
                    // group (submix): the effect goes in front of it
                    auto isEnd = [&edit] (const juce::String& id) { return id == "main" || isMasterModule (edit, id) || id.startsWithChar ('g'); };

                    // Sends are not a path of the track (2026-10-24, R1):
                    // marked edges and the post-sends behind the last
                    // module stay where they are, otherwise the module would also land
                    // behind the reverb
                    juce::StringArray complex, sends, post;
                    auto chain = ownChainOf (edit, plan.trackId, complex, sends, &post);
                    const auto last = chain.isEmpty() ? juce::String() : chain[chain.size() - 1];
                    auto pathTargets = [&] (const juce::String& id)
                    {
                        juce::StringArray out;

                        for (auto& to : targetsOf (edit, findRouteNode (edit, id)))
                            if (! isSendEdge (edit, id, to) && ! (id == last && post.contains (to)))
                                out.add (to);

                        return out;
                    };

                    juce::StringArray reach, todo { plan.trackId };

                    while (! todo.isEmpty())
                    {
                        auto id = todo[0];
                        todo.remove (0);

                        if (isEnd (id) || reach.contains (id))
                            continue;

                        reach.add (id);
                        todo.addArray (pathTargets (id));
                    }

                    for (auto& id : reach)
                        for (auto& to : pathTargets (id))
                            if (isEnd (to))
                            {
                                plan.dropFrom.add (id); plan.dropTo.add (to);
                                plan.linkIn.addIfNotAlreadyThere (id);
                                plan.linkOut.addIfNotAlreadyThere (to);
                                plan.inLevel[id] = edgeLevel (edit, id, to);
                            }

                    if (! plan.linkIn.isEmpty())
                    {
                        if (auto err = checkClass (classOutput (cls), "audio", "main"); err.isNotEmpty())
                            { plan.error = err; return plan; }
                    }
                    else
                    {
                        // No path to main: at the end of the chain (node without target)
                        for (auto& id : reach)
                            if (pathTargets (id).isEmpty())
                                plan.linkIn.add (id);

                        // An instrument turns the unwired MIDI chain into audio:
                        // it goes to main (or the master chain) like with
                        // pickInstrument — otherwise the first clip stays silent
                        if (classInput (cls) == "midi" && classOutput (cls) == "audio")
                            plan.linkOut.add (mainEntry (edit));
                    }

                    for (auto& id : plan.linkIn)
                        if (auto err = checkClass (findRouteNode (edit, id).out, classInput (cls), {}); err.isNotEmpty())
                            { plan.error = err; return plan; }

                    // The post-sends move along to the new chain end (like
                    // setChain): chain simple, fader at the end
                    if (plan.linkIn.contains (last))
                        for (auto& to : post)
                            plan.moveSends.push_back ({ last, to, edgeLevel (edit, last, to), isSendEdge (edit, last, to) });
                }
            }

            return plan;
        }

        // An error (only at: chain) takes the new module out again: nothing
        // stays loose in the project
        juce::String applySplice (te::Edit& edit, const SplicePlan& plan, const juce::String& id)
        {
            if (plan.chainNode.isNotEmpty())
            {
                auto chain = plan.chain;
                chain.set (chain.size() - 1, id);
                auto err = setNodeChain (edit, plan.chainNode, chain);

                if (err.isNotEmpty())
                    removePluginModule (edit, id);

                return err;
            }

            for (int i = 0; i < plan.dropFrom.size(); ++i)
                disconnectNodes (edit, plan.dropFrom[i], plan.dropTo[i]);

            for (auto& from : plan.linkIn)
                connectNodes (edit, from, id, plan.inLevel.count (from) > 0 ? plan.inLevel.at (from) : 1.0);

            for (auto& to : plan.linkOut)
                connectNodes (edit, id, to, plan.outLevel.count (to) > 0 ? plan.outLevel.at (to) : 1.0);

            for (auto& m : plan.moveSends)
            {
                disconnectNodes (edit, m.from, m.to);
                connectNodes (edit, id, m.to, m.level, m.send);
            }

            return {};
        }
    }

    namespace
    {
        // Search the plugin folders of all formats and enter them in the knownPluginList
        // of the engine; each plugin only once (LV2 delivers the same
        // via several search paths/bundles)
        // Per plugin file the result of the last scan (process lifetime,
        // message thread only): findAllTypesForFile loads every plugin — the
        // full scan took 15 s on the message thread (play and everything
        // else waited), on every listPlugins and every UI reload.
        // Only a new or changed file is scanned again (modification time;
        // LV2 delivers URIs without a file — they stay until restart).
        // With the plugin sandbox a child process scans (dawd --plugin-scan): a
        // plugin that crashes during the scan does not take dawd down; the file
        // (after a second crash) is then in the cache with error (until it changes) and in
        // listPlugins scanErrors. A file slower than 10 s is pending (listPlugins
        // scanPending) until its scan in the background ends — the next
        // scanPlugins takes the result over.
        struct ScannedFile
        {
            juce::Time modified;
            std::vector<juce::PluginDescription> descs;
            juce::String format, file, error;
            bool pending = false;
        };

        // A project opened before its plugins were in the known list (first start
        // with a fresh config folder, a plugin installed just now): the engine
        // finds no description, the plugin has no instance and an empty format
        // and stays silent, also after the scan, until the project is opened
        // again. So load such plugins as soon as the scan knows them, in the
        // active and the parked projects.
        void loadPluginsFoundLate (DawdContext& ctx)
        {
            const auto types = ctx.engine->getPluginManager().knownPluginList.getTypes();
            auto found = [&types] (const juce::PluginDescription& desc)
            {
                return std::any_of (types.begin(), types.end(), [&desc] (auto& t)
                                    { return t.name == desc.name || (desc.uniqueId != 0 && t.uniqueId == desc.uniqueId); });
            };

            auto load = [&found] (te::Edit& edit)
            {
                for (auto* p : te::getAllPlugins (edit, true))
                    if (auto* ep = dynamic_cast<te::ExternalPlugin*> (p);
                        ep != nullptr && ep->getAudioPluginInstance() == nullptr
                        && ep->desc.pluginFormatName.isEmpty() && found (ep->desc))
                    {
                        ep->forceFullReinitialise();
                        notePluginStatusChange();
                        std::cerr << ("[plugins] " + ep->getName() + " loaded after the scan\n");
                    }
            };

            if (ctx.edit != nullptr)
                load (*ctx.edit);

            for (auto& slot : ctx.parked)
                if (slot.edit != nullptr)
                    load (*slot.edit);
        }

        std::map<juce::String, ScannedFile>& scanCache()
        {
            static std::map<juce::String, ScannedFile> cache;
            return cache;
        }

        juce::Time modifiedOf (const juce::String& file)
        {
            return juce::File::isAbsolutePath (file) ? juce::File (file).getLastModificationTime() : juce::Time();
        }

        // Late results of the background scans into the cache (message thread)
        void takeLateScans()
        {
            auto& cache = scanCache();

            for (auto& late : takeLateScanResults())
                if (auto it = cache.find (late.format + "|" + late.file); it != cache.end() && it->second.pending)
                {
                    it->second.descs = std::move (late.result.descs);
                    it->second.error = late.result.error;
                    it->second.pending = false;
                }
        }

        // New or changed files of a format (not in the cache or another
        // modification time), each once: LV2 lists a bundle once per plugin in
        // it, and one scan returns all of them. A slow bundle would otherwise go
        // to the background once per plugin, 10 s each
        juce::StringArray filesToScan (const juce::String& format, const juce::StringArray& files)
        {
            auto& cache = scanCache();
            juce::StringArray todo;

            for (auto& file : files)
                if (auto it = cache.find (format + "|" + file); it == cache.end() || it->second.modified != modifiedOf (file))
                    todo.addIfNotAlreadyThere (file);

            return todo;
        }

        void storeScan (const juce::String& format, const juce::StringArray& todo, std::vector<PluginScanResult>& scanned)
        {
            // One line per real scan: a listPlugins from the cache writes none
            // (the suite checks that instead of a wall-clock limit). In one
            // write: scan children in the background share this stderr
            std::cerr << ("[plugins] scanned " + juce::String (todo.size()) + " files (" + format + ")\n");

            for (int i = 0; i < todo.size() && i < (int) scanned.size(); ++i)
                scanCache().insert_or_assign (format + "|" + todo[i],
                                              ScannedFile { modifiedOf (todo[i]), std::move (scanned[(size_t) i].descs),
                                                            format, todo[i], scanned[(size_t) i].error,
                                                            scanned[(size_t) i].pending });
        }

        std::vector<juce::PluginDescription> scanPlugins (DawdContext& ctx)
        {
            auto& pm = ctx.engine->getPluginManager();
            std::vector<juce::PluginDescription> out;
            juce::StringArray seen;
            auto& cache = scanCache();
            const auto known = pm.knownPluginList.getNumTypes();

            takeLateScans();

            for (auto format : pm.pluginFormatManager.getFormats())
            {
                if (! format->canScanForPlugins())
                    continue;

                const auto files = format->searchPathsForPlugins (format->getDefaultLocationsToSearch(), true);

                // New or changed files: in a child process, with and without
                // sandbox (usually done before by prescanPlugins, off the
                // message thread). Without sandbox only the plugins run in
                // the process: a file that hangs or crashes on load (the
                // Wine bridge on a cold start) must not hold up or end unidaw
                auto todo = filesToScan (format->getName(), files);

                if (! todo.isEmpty() && prescanRunning)
                    todo.clear();

                if (! todo.isEmpty())
                {
                    auto scanned = scanPluginFilesInChild (format->getName(), todo);
                    storeScan (format->getName(), todo, scanned);
                }

                for (auto file : files)
                {
                    auto it = cache.find (format->getName() + "|" + file);

                    if (it == cache.end())
                        continue;

                    for (auto& desc : it->second.descs)
                    {
                        auto* d = &desc;
                        auto key = d->pluginFormatName + ":" + d->name + ":" + juce::String::toHexString (d->uniqueId);

                        if (seen.contains (key))
                            continue;

                        seen.add (key);
                        pm.knownPluginList.addType (*d);
                        out.push_back (*d);
                    }
                }
            }

            if (pm.knownPluginList.getNumTypes() > known)
                loadPluginsFoundLate (ctx);

            return out;
        }

        // Files whose scan failed (crash, deadline) — from the cache
        juce::Array<juce::var> scanErrors()
        {
            juce::Array<juce::var> errors;

            for (auto& [key, sf] : scanCache())
                if (sf.error.isNotEmpty())
                {
                    auto o = new juce::DynamicObject();
                    o->setProperty ("format", sf.format);
                    o->setProperty ("file", sf.file);
                    o->setProperty ("error", sf.error);
                    errors.add (juce::var (o));
                }

            return errors;
        }

        // Files whose scan still runs in the background (slower than 10 s)
        juce::Array<juce::var> scanPending()
        {
            juce::Array<juce::var> pending;

            for (auto& [key, sf] : scanCache())
                if (sf.pending)
                {
                    auto o = new juce::DynamicObject();
                    o->setProperty ("format", sf.format);
                    o->setProperty ("file", sf.file);
                    pending.add (juce::var (o));
                }

            return pending;
        }
    }

    // Before listPlugins, on the thread of the HTTP connection: the scan child
    // for new or changed files runs here, not on the message thread — the
    // first scan of a fresh instance took 10–13 s, and every other command
    // waited that long. The message thread only lists the files and takes the
    // results into the cache; listPlugins then finds them there. One prescan
    // at a time: a second listPlugins waits and finds the cache full. Without
    // sandbox the scan loads the plugins in the process — that stays on the
    // message thread (scanPlugins).
    void prescanPlugins (DawdContext& ctx)
    {
        static std::mutex one;
        std::lock_guard<std::mutex> l (one);
        prescanRunning = true;
        struct Done { ~Done() { prescanRunning = false; } } done;

        // fn on the message thread, wait for it; false = no answer in 600 s
        auto onMessageThread = [&ctx] (std::function<void()> fn)
        {
            auto p = std::make_shared<std::promise<void>>();
            auto f = p->get_future();
            callWhenSwappedBack (ctx, [p, fn] { fn(); p->set_value(); });
            return f.wait_for (std::chrono::seconds (600)) == std::future_status::ready;
        };

        struct Todo { juce::String format; juce::StringArray files; std::vector<PluginScanResult> scanned; };
        auto todos = std::make_shared<std::vector<Todo>>();

        if (! onMessageThread ([&ctx, todos]
            {
                takeLateScans();

                for (auto format : ctx.engine->getPluginManager().pluginFormatManager.getFormats())
                    if (format->canScanForPlugins())
                        if (auto files = filesToScan (format->getName(),
                                                      format->searchPathsForPlugins (format->getDefaultLocationsToSearch(), true));
                            ! files.isEmpty())
                            todos->push_back ({ format->getName(), files, {} });
            }))
            return;

        if (todos->empty())
            return;

        // The scan child ends when the thread that started it ends
        // (PR_SET_PDEATHSIG counts threads): a slow file goes on in the
        // background after listPlugins has answered, so the child starts on a
        // thread that lives as long as unidaw, not on the connection thread.
        // The formats scan in parallel, one thread each.
        static auto* scanThreads = new juce::ThreadPool (4);
        std::vector<std::future<void>> ready;

        for (size_t k = 0; k < todos->size(); ++k)
        {
            auto scanned = std::make_shared<std::promise<void>>();
            ready.push_back (scanned->get_future());

            scanThreads->addJob ([todos, k, scanned]
            {
                auto& t = (*todos)[k];
                t.scanned = scanPluginFilesInChild (t.format, t.files);
                scanned->set_value();
            });
        }

        for (auto& f : ready)
            f.wait();

        onMessageThread ([&ctx, todos]
        {
            for (auto& t : *todos)
                storeScan (t.format, t.files, t.scanned);

            scanPlugins (ctx);   // from the cache: known list, plugins an open project waits for
        });
    }

    std::vector<juce::PluginDescription> scannedPlugins (DawdContext& ctx)
    {
        return scanPlugins (ctx);
    }

    // Plugins: everything installed (default — the UI) or with core: true only
    // the core set (dawd/plugin-profiles/coreset.json, one entry per plugin in the
    // preferred format, formats = all present) — the MCP layer sets
    // core for agents. query = all words in name/category/purpose/vendor,
    // class = instrument | audioFx | midiFx, several with a comma. ara: true = only the ones that can
    // edit the audio of a clip (setClipAra).
    juce::var opListPlugins (DawdContext& ctx, const juce::var& cmd)
    {
        struct Entry { juce::String name, format, uid, cls, vendor, version; bool ara = false; };
        std::vector<Entry> all;

        for (auto& b : builtins)
            if (juce::String (b.type) != LayerSumPlugin::xmlTypeName)
                all.push_back ({ b.name, "builtin", b.type, b.cls, "unidaw", {} });

        for (auto& d : scanPlugins (ctx))
            all.push_back ({ d.name, d.pluginFormatName, juce::String::toHexString (d.uniqueId),
                             d.isInstrument ? "instrument" : "audioFx", d.manufacturerName, d.version, d.hasARAExtension });

        const bool araOnly = (bool) cmd.getProperty ("ara", false);
        const bool core = (bool) cmd.getProperty ("core", false) && ! araOnly;
        auto classes = juce::StringArray::fromTokens (cmd.getProperty ("class", {}).toString(), ", ", {});   // one or several
        classes.removeEmptyStrings();
        auto words = juce::StringArray::fromTokens (cmd.getProperty ("query", {}).toString().toLowerCase(), true);
        words.removeEmptyStrings();

        auto entryVar = [] (const Entry& e, const CoreEntry* c)
        {
            auto o = new juce::DynamicObject();
            o->setProperty ("name", e.name);
            o->setProperty ("format", e.format);
            o->setProperty ("uid", e.uid);
            o->setProperty ("class", e.cls);

            if (e.vendor.isNotEmpty())
                o->setProperty ("vendor", e.vendor);

            if (e.version.isNotEmpty())
                o->setProperty ("version", e.version);

            if (e.ara)
                o->setProperty ("ara", true);

            if (c != nullptr)
            {
                o->setProperty ("category", c->category);
                o->setProperty ("purpose", c->purpose);
            }

            auto slug = profileSlug (e.format, e.uid);
            o->setProperty ("profile", profilesDirectory().getChildFile (slug + ".json").existsAsFile());
            return o;
        };

        auto matches = [&] (const Entry& e, const CoreEntry* c)
        {
            if ((! classes.isEmpty() && ! classes.contains (e.cls)) || (araOnly && ! e.ara))
                return false;

            auto hay = (e.name + " " + e.vendor + (c != nullptr ? " " + c->category + " " + c->purpose : juce::String())).toLowerCase();

            // per search word a word that starts with it — "amp" matches "amp-like",
            // not "Sampler" (field test 1k)
            juce::StringArray tokens;
            juce::String cur;

            for (auto ch : hay)
            {
                if (juce::CharacterFunctions::isLetterOrDigit (ch))
                    cur += juce::String::charToString (ch);
                else if (cur.isNotEmpty())
                    tokens.add (cur), cur.clear();
            }

            if (cur.isNotEmpty())
                tokens.add (cur);

            for (auto& w : words)
            {
                bool found = false;

                for (auto& t : tokens)
                    found = found || t.startsWith (w);

                if (! found && ! (w.containsChar (' ') && hay.contains (w)))
                    return false;
            }

            return true;
        };

        juce::Array<juce::var> plugins;

        if (core)
        {
            for (auto& c : coreSet())
            {
                const Entry* pick = nullptr;
                juce::StringArray formats;

                for (auto& e : all)
                    if (e.name.equalsIgnoreCase (c.name))
                    {
                        formats.addIfNotAlreadyThere (e.format);

                        if (pick == nullptr || e.format.equalsIgnoreCase (c.format))
                            pick = &e;
                    }

                if (pick == nullptr || ! matches (*pick, &c))
                    continue;

                auto* o = entryVar (*pick, &c);
                o->setProperty ("formats", formats);
                plugins.add (juce::var (o));
            }
        }
        else
        {
            for (auto& e : all)
                if (matches (e, coreEntryFor (e.name)))
                {
                    plugins.add (juce::var (entryVar (e, coreEntryFor (e.name))));
                }
        }

        auto r = resultObj (true, { { "plugins", plugins } });

        // Only inside batch or search while the plugin scan runs (an HTTP
        // listPlugins waits for it): the list holds the plugins scanned so far
        if (prescanRunning)
            r.getDynamicObject()->setProperty ("scanning", true);

        // Plugin files whose scan failed (crash in the scan child, deadline)
        if (auto errors = scanErrors(); ! errors.isEmpty())
            r.getDynamicObject()->setProperty ("scanErrors", errors);

        // Plugin files that are slow to load: their scan goes on in the
        // background, they show up in a later listPlugins
        if (auto pending = scanPending(); ! pending.isEmpty())
            r.getDynamicObject()->setProperty ("scanPending", pending);

        if (core)
            r.getDynamicObject()->setProperty ("note", juce::String::fromUTF8 ("core set only — listPlugins {all: true} lists every installed plugin"));

        return r;
    }

    // Plugin into the project: a module in the routing matrix, unwired.
    // Shortcut track + at: "start" (directly behind the track, in front of its
    // previous targets) or "end" (in front of main or the master chain on the paths of the track, without
    // a path to main at the end of its chain) — only if the types fit.
    namespace
    {
        // Resolve the plugin: built-in (name or type) or scanned plugin —
        // plugins with the same name in several formats (e.g. testgain as VST3 and
        // LV2) are told apart by the optional filter format/uid from listPlugins
        struct ResolvedPlugin
        {
            juce::ValueTree state;
            juce::String name, format, uid, cls, error;
        };

        juce::String loadKit (te::SamplerPlugin& sampler, const juce::String& kit)
        {
            auto dir = kitsDirectory().getChildFile (kit);
            auto json = juce::JSON::parse (dir.getChildFile ("kit.json"));
            auto* sounds = json.getProperty ("sounds", {}).getArray();

            if (sounds == nullptr || sounds->isEmpty())
                return "drum kit missing: " + dir.getChildFile ("kit.json").getFullPathName();

            for (auto& s : *sounds)
            {
                auto file = dir.getChildFile (s.getProperty ("file", {}).toString());
                auto note = (int) s.getProperty ("note", 36);

                if (! file.existsAsFile())
                    return "drum kit sample missing: " + file.getFullPathName();

                if (auto err = sampler.addSound (file.getFullPathName(), s.getProperty ("name", {}).toString(), 0.0, 0.0, 0.0f); err.isNotEmpty())
                    return err;

                auto idx = sampler.getNumSounds() - 1;
                sampler.setSoundParams (idx, note, note, note);
                sampler.setSoundOpenEnded (idx, true);
                sampler.setSoundGroups (idx, 0, (int) s.getProperty ("choke", 0));   // hats: closed stops open
            }

            return {};
        }

        ResolvedPlugin resolvePlugin (DawdContext& ctx, const juce::String& name, const juce::String& format,
                                      const juce::String& uid)
        {
            ResolvedPlugin r;
            r.name = name;

            // Display name of the engine per built-in type ("4-Band Equaliser"
            // for "Equaliser") — recipes stored it (field test 1f:
            // applyRecipe "unknown plugin: 4-Band Equaliser")
            static std::map<juce::String, juce::String> engineNames;

            if (engineNames.empty())
                for (auto& b : builtins)
                    if (auto p = ctx.edit->getPluginCache().createNewPlugin (b.type, {}))
                        engineNames[b.type] = p->getName();

            // The name decides, the uid only when no built-in has that name:
            // Sampler and Drum Kit share the type "sampler"
            const Builtin* hit = nullptr;

            if (format.isEmpty() || format.equalsIgnoreCase ("builtin"))
            {
                for (auto& b : builtins)
                    if (hit == nullptr && (name.equalsIgnoreCase (b.name) || name.equalsIgnoreCase (b.type) || name.equalsIgnoreCase (engineNames[b.type])))
                        hit = &b;

                for (auto& b : builtins)
                    if (hit == nullptr && uid.isNotEmpty() && uid.equalsIgnoreCase (b.type))
                        hit = &b;
            }

            if (hit != nullptr)
                if (auto p = ctx.edit->getPluginCache().createNewPlugin (hit->type, {}))
                {
                    if (hit->kit != nullptr)
                        if (auto* sp = dynamic_cast<te::SamplerPlugin*> (p.get()))
                            if (auto err = loadKit (*sp, hit->kit); err.isNotEmpty())
                            {
                                r.error = err;
                                return r;
                            }

                    // The phaser lifts some tones by up to 12.7 dB and takes
                    // others away: a new one stays as loud as its input. Songs and
                    // presets from before do not have the value and stay as they were.
                    if (auto* ph = dynamic_cast<te::PhaserPlugin*> (p.get()))
                        ph->levelMatch = true;

                    r.state = p->state;
                    r.name = hit->name;
                    r.format = "builtin";
                    r.uid = hit->type;
                    r.cls = hit->cls;
                }

            if (! r.state.isValid())
            {
                juce::PluginDescription desc;

                // Without format and uid the same plugin is chosen on every
                // machine, not the first hit of the scan: the format of the
                // core set, else VST3 (Surge XT, sfizz and Dragonfly exist as
                // VST3 and LV2)
                auto* core = coreEntryFor (name);
                auto rank = [&] (const juce::PluginDescription& t)
                {
                    return core != nullptr && t.pluginFormatName.equalsIgnoreCase (core->format) ? 0
                         : t.pluginFormatName == "VST3" ? 1 : 2;
                };

                auto find = [&]
                {
                    for (auto& t : ctx.engine->getPluginManager().knownPluginList.getTypes())
                        if (t.name.equalsIgnoreCase (name)
                            && (format.isEmpty() || t.pluginFormatName.equalsIgnoreCase (format))
                            && (uid.isEmpty() || juce::String::toHexString (t.uniqueId).equalsIgnoreCase (uid))
                            && (desc.name.isEmpty() || rank (t) < rank (desc)))
                            desc = t;
                };

                find();

                // Newly installed and not yet scanned (Dexed after the
                // installation): search the plugin folders once
                if (desc.name.isEmpty())
                {
                    scanPlugins (ctx);
                    find();
                }

                if (desc.name.isEmpty())
                {
                    r.error = "unknown plugin: " + name;

                    // The scan after the start is not done yet (it does not
                    // run a second time on the message thread)
                    if (prescanRunning)
                        r.error += juce::String::fromUTF8 (" (the plugin scan is still running — try again when listPlugins answers)");

                    return r;
                }

                r.state = te::ExternalPlugin::create (*ctx.engine, desc);
                r.format = desc.pluginFormatName;
                r.uid = juce::String::toHexString (desc.uniqueId);
                r.cls = desc.isInstrument ? "instrument" : "audioFx";
            }

            return r;
        }
    }

    juce::String pluginKey (const juce::String& format, const juce::String& name)
    {
        return (format + "|" + name).toLowerCase();
    }

    std::set<juce::String> installedPluginKeys (DawdContext& ctx)
    {
        std::set<juce::String> keys;

        for (auto& d : scanPlugins (ctx))
            keys.insert (pluginKey (d.pluginFormatName, d.name));

        return keys;
    }

    bool pluginScanRunning()
    {
        return prescanRunning || ! scanPending().isEmpty();
    }

    juce::ValueTree newPluginState (DawdContext& ctx, const juce::String& name, const juce::String& format,
                                    const juce::String& uid, juce::String& error, juce::String* cls)
    {
        auto r = resolvePlugin (ctx, name, format, uid);
        error = r.error;

        if (cls != nullptr)
            *cls = r.cls;
        return r.error.isEmpty() ? r.state : juce::ValueTree();
    }

    namespace
    {
        // paramQuery of pluginInfo and listParameters: a name with all
        // words ("filter cutoff"); if none has all, names with one of them
        // (anyWord, the answer then carries note) — agents ask for several
        // controls at once ("filter amp attack", field test 1k/1m/1n:
        // 0 hits). '|' separates alternatives ("tune|amp attack": a name
        // with all words of one of them; field test stil-1: 0 hits without
        // a hint). Synonyms: glide, portamento and legato name the same knob
        // (4OSC calls its glide time "Legato" — agents searched "glide" and
        // took 4OSC for having no portamento, 2026-10-29)
        bool paramWordIn (const juce::String& label, const juce::String& word)
        {
            static const juce::StringArray glide { "glide", "portamento", "porta", "legato" };

            if (label.contains (word))
                return true;

            if (glide.contains (word))
                for (auto& s : glide)
                    if (label.contains (s))
                        return true;

            return false;
        }

        struct ParamQuery
        {
            static constexpr const char* note = "no parameter name has all words of paramQuery: listed are the names with any of them";

            ParamQuery (te::Plugin& p, const juce::var& cmd) : plugin (p)
            {
                text = cmd.getProperty ("paramQuery", {}).toString().trim();

                for (auto& alt : juce::StringArray::fromTokens (text.toLowerCase(), "|", {}))
                {
                    auto w = juce::StringArray::fromTokens (alt, true);
                    w.removeEmptyStrings();

                    if (! w.isEmpty())
                        alternatives.push_back (w);
                }

                if (alternatives.size() == 1)
                    words = alternatives.front();

                anyWord = words.size() > 1;

                for (auto* param : plugin.getAutomatableParameters())
                    anyWord = anyWord && ! matches (*param, true);
            }

            bool matches (te::AutomatableParameter& p) const { return matches (p, ! anyWord); }

            // Hint for the answer: anyWord, or no hit
            juce::String noteFor (int matched) const
            {
                if (anyWord)
                    return note;

                if (matched == 0 && ! alternatives.empty())
                    return juce::String::fromUTF8 ("no parameter name matches paramQuery '") + text
                           + juce::String::fromUTF8 ("' — words match parts of names, '|' separates alternatives; without paramQuery all are listed");

                return {};
            }

            te::Plugin& plugin;
            juce::String text;
            juce::StringArray words;
            std::vector<juce::StringArray> alternatives;
            bool anyWord = false;

        private:
            bool matches (te::AutomatableParameter& p, bool all) const
            {
                const auto label = parameterLabel (plugin, p).toLowerCase();

                if (alternatives.size() > 1)
                {
                    for (auto& alt : alternatives)
                    {
                        bool hit = true;

                        for (auto& w : alt)
                            hit = hit && paramWordIn (label, w);

                        if (hit)
                            return true;
                    }

                    return false;
                }

                bool hit = all || words.isEmpty();

                for (auto& w : words)
                    hit = all ? hit && paramWordIn (label, w) : hit || paramWordIn (label, w);

                return hit;
            }
        };

        // Numbers of a name ("Pulse Width 2" -> {"2"})
        juce::StringArray numbersIn (const juce::String& s)
        {
            juce::StringArray out;
            juce::String cur;

            for (auto c : s + " ")
            {
                if (juce::CharacterFunctions::isDigit (c))
                    cur += c;
                else if (cur.isNotEmpty())
                    out.add (cur), cur.clear();
            }

            return out;
        }

        // Replace whole number from -> to ("Wave 1 = square" -> "Wave 2 = square",
        // but not the 1 in "12")
        juce::String replaceNumber (const juce::String& s, const juce::String& from, const juce::String& to)
        {
            juce::String out;
            int i = 0;

            while (i < s.length())
            {
                auto isDigitAt = [&s] (int k) { return k >= 0 && k < s.length() && juce::CharacterFunctions::isDigit (s[k]); };

                if (s.substring (i).startsWith (from) && ! isDigitAt (i - 1) && ! isDigitAt (i + from.length()))
                {
                    out += to;
                    i += from.length();
                }
                else
                {
                    out += s[i++];
                }
            }

            return out;
        }

        // Measurement of a parameter (sameAs follows the measured representative; the
        // number of the representative is rewritten to its own in needs —
        // "Pulse Width 2" needs "Wave 2 = square", not "Wave 1")
        juce::var measuredFor (const juce::var& measured, const juce::String& name)
        {
            auto m = measured.getProperty (juce::Identifier (name), {});

            if (! m.hasProperty ("sameAs"))
                return m;

            auto source = m.getProperty ("sameAs", {}).toString();
            m = measured.getProperty (juce::Identifier (source), {});
            auto* needs = m.getProperty ("needs", {}).getArray();
            auto from = numbersIn (source), to = numbersIn (name);

            if (needs == nullptr || from.size() != to.size() || from == to)
                return m;

            juce::Array<juce::var> renamed;

            for (auto& n : *needs)
            {
                auto s = n.toString();

                for (int k = 0; k < from.size(); ++k)
                    if (from[k] != to[k])
                        s = replaceNumber (s, from[k], to[k]);

                renamed.add (s);
            }

            // Copy — the loaded profile stays unchanged
            auto copy = new juce::DynamicObject (*m.getDynamicObject());
            copy->setProperty ("needs", renamed);
            return juce::var (copy);
        }
    }

    juce::var profileMeasurement (const juce::var& measured, const juce::String& name)
    {
        return measuredFor (measured, name);
    }

    // Profile of a plugin: {plugin} (a module in the project) or {name,
    // format?, uid?} (is loaded briefly). Core set entry (category, purpose),
    // parameters with curve (paramQuery/limit), presets (categories),
    // measured profile and short note from dawd/plugin-profiles.
    juce::var opPluginInfo (DawdContext& ctx, const juce::var& cmd)
    {
        te::Plugin::Ptr temp;
        te::Plugin* plugin = nullptr;
        juce::String id;

        if (cmd.hasProperty ("plugin"))
        {
            plugin = pluginFor (ctx, cmd, id);

            if (plugin == nullptr)
                return resultObj (false, { { "error", "no such plugin: " + id } });
        }
        else
        {
            auto resolved = resolvePlugin (ctx, cmd.getProperty ("name", {}).toString(),
                                           cmd.getProperty ("format", {}).toString(), cmd.getProperty ("uid", {}).toString());

            if (resolved.error.isNotEmpty())
                return resultObj (false, { { "error", resolved.error } });

            temp = ctx.edit->getPluginCache().createNewPlugin (resolved.state);

            if (temp == nullptr)
                return resultObj (false, { { "error", "cannot load " + resolved.name } });

            if (auto* ep = dynamic_cast<te::ExternalPlugin*> (temp.get()))
                ep->initialiseFully();

            plugin = temp.get();
        }

        juce::String name = pluginDisplayName (*plugin), format = "builtin", uid = plugin->getPluginType(), vendor = "unidaw", version;

        if (auto* ep = dynamic_cast<te::ExternalPlugin*> (plugin))
        {
            name = ep->desc.name;
            format = ep->desc.pluginFormatName;
            uid = juce::String::toHexString (ep->desc.uniqueId);
            vendor = ep->desc.manufacturerName;
            version = ep->desc.version;
        }
        else if (cmd.hasProperty ("name"))
            name = cmd.getProperty ("name", {}).toString();   // "Drum Kit" is a sampler with a kit

        auto o = new juce::DynamicObject();
        o->setProperty ("name", name);
        o->setProperty ("format", format);
        o->setProperty ("uid", uid);
        o->setProperty ("vendor", vendor);

        if (version.isNotEmpty())
            o->setProperty ("version", version);

        if (id.isNotEmpty())
            o->setProperty ("plugin", id);

        if (auto* c = coreEntryFor (name))
        {
            o->setProperty ("core", true);
            o->setProperty ("category", c->category);
            o->setProperty ("purpose", c->purpose);
        }
        else
            o->setProperty ("core", false);

        // Measured profile (tools/profile_plugin.py): per parameter, what it does
        auto slug = profileSlug (format, uid);
        auto prof = loadProfile (slug);
        auto measured = prof.getProperty ("measured", {}).getProperty ("parameters", {});

        // Parameters: name, scale, range as text; filter for large synths
        const ParamQuery query (*plugin, cmd);
        const int limit = juce::jlimit (1, 1000, (int) cmd.getProperty ("limit", 80));
        juce::Array<juce::var> params;
        int total = 0, matched = 0;

        for (auto* p : plugin->getAutomatableParameters())
        {
            ++total;
            auto label = parameterLabel (*plugin, *p);

            if (! query.matches (*p) || ++matched > limit)
                continue;

            auto shape = parameterShape (*p, 5);
            auto* texts = shape.getProperty ("texts", {}).getArray();
            auto po = new juce::DynamicObject();
            po->setProperty ("name", label);
            po->setProperty ("scale", shape.getProperty ("scale", {}));
            po->setProperty ("from", texts != nullptr ? texts->getFirst()[1] : juce::var());
            po->setProperty ("to", texts != nullptr ? texts->getLast()[1] : juce::var());
            po->setProperty ("now", p->getCurrentValueAsString());

            if (shape.hasProperty ("options"))
                po->setProperty ("options", shape.getProperty ("options", {}));

            if (auto m = measuredFor (measured, label); m.isObject())
            {
                po->setProperty ("does", m.getProperty ("summary", {}));
                po->setProperty ("strength", m.getProperty ("strength", {}));

                if (m.hasProperty ("needs"))
                    po->setProperty ("needs", m.getProperty ("needs", {}));
            }

            params.add (juce::var (po));
        }

        o->setProperty ("parameterCount", total);
        o->setProperty ("parameters", params);

        if (matched > limit)
            o->setProperty ("parametersTruncated", juce::String (matched - limit) + juce::String::fromUTF8 (" more — narrow with paramQuery or raise limit"));

        if (auto n = query.noteFor (matched); n.isNotEmpty())
            o->setProperty ("note", n);

        juce::Array<juce::var> settings;

        for (auto& st : pluginSettings (*plugin))
            settings.add (settingVar (st));

        if (! settings.isEmpty())
            o->setProperty ("settings", settings);

        // Presets: only the overview (listPresets for the list)
        {
            auto presets = presetsFor (ctx, *plugin);
            std::map<juce::String, int> cats;

            for (auto& e : presets)
                cats[e.category]++;

            juce::Array<juce::var> catList;

            for (auto& [c, n] : cats)
            {
                auto co = new juce::DynamicObject();
                co->setProperty ("name", c);
                co->setProperty ("count", n);
                catList.add (juce::var (co));
            }

            o->setProperty ("presets", (int) presets.size());
            o->setProperty ("presetCategories", catList);
        }

        o->setProperty ("profileId", slug);

        if (! prof.isVoid())
        {
            // Short version — the measuring points per parameter are in the file
            auto m = prof.getProperty ("measured", {});
            auto mo = new juce::DynamicObject();
            mo->setProperty ("signal", m.getProperty ("signal", {}));
            mo->setProperty ("generated", prof.getProperty ("generated", {}));
            mo->setProperty ("file", profilesDirectory().getChildFile (slug + ".json").getFullPathName());
            o->setProperty ("measured", juce::var (mo));
        }

        if (auto notes = loadNotes (slug); notes.isNotEmpty())
            o->setProperty ("notes", notes);

        // Recipes in which the plugin occurs (recipe catalog)
        o->setProperty ("recipes", recipesWithPlugin (ctx, format, uid, 10));

        o->setProperty ("ok", true);
        return juce::var (o);
    }

    namespace
    {
        // Load the external plugin of a new module. If that fails, the module
        // goes again: without an instance it has no parameters and passes
        // nothing — the next setParameter would only say "no such parameter"
        juce::String loadModulePlugin (te::Edit& edit, const juce::String& id)
        {
            auto* ep = dynamic_cast<te::ExternalPlugin*> (modulePlugin (*findModuleTrack (edit, id)));

            if (ep == nullptr)
                return {};

            ep->initialiseFully();

            const auto reason = ep->getLoadError();

            if (reason.isEmpty())
                return {};

            const auto name = ep->getName();
            removePluginModule (edit, id);
            return "cannot load " + name + ": " + reason;
        }
    }

    juce::var addInstrumentToTrack (DawdContext& ctx, int trackIndex, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto users = userTracks (edit);

        if (trackIndex < 0 || trackIndex >= users.size())
            return resultObj (false, { { "error", "no such track: " + juce::String (trackIndex) } });

        auto* track = users[trackIndex];

        if (laneGroupOf (*track) != nullptr)
            return resultObj (false, { { "error", "pick the instrument on the group track, not a lane" } });

        if (! isMidiTrack (*track))
            return resultObj (false, { { "error", "not a MIDI track (createTrack {type: 'midi'} makes one)" } });

        auto resolved = resolvePlugin (ctx, cmd.getProperty ("instrument", {}).toString(),
                                       cmd.getProperty ("format", {}).toString(), cmd.getProperty ("uid", {}).toString());

        if (resolved.error.isNotEmpty())
            return resultObj (false, { { "error", resolved.error } });

        if (resolved.cls != "instrument")
            return resultObj (false, { { "error", "not an instrument: " + resolved.name } });

        auto trackId = "t" + juce::String (trackIndex);
        const auto stack = layerStackOf (edit, trackId);
        const auto layer = moduleIdFor (edit, cmd.getProperty ("layer", {}).toString());

        if (cmd.hasProperty ("layer") && ! (stack && stack->ids().contains (layer)))
            return resultObj (false, { { "error", cmd.getProperty ("layer", {}).toString() + " is not a layer of " + track->getName()
                                                  + (stack ? " (layers: " + stack->ids().joinIntoString (", ") + ")" : juce::String()) } });

        if (stack && stack->layers.size() > 1 && layer.isEmpty())
            return resultObj (false, { { "error", track->getName() + " plays the layers " + stack->ids().joinIntoString (", ")
                                                  + juce::String::fromUTF8 (" — name the one to replace (layer), or add one (addLayer)") } });

        // If the track already has an instrument (directly or behind MIDI
        // effects), it is replaced in its place — with its
        // outputs (effect chain) and its name (field test 1e: the
        // new one ran in parallel past the chain, the old one kept playing)
        juce::String oldId, feeder = trackId;

        for (auto& t1 : targetsOf (edit, findRouteNode (edit, trackId)))
        {
            auto n1 = findRouteNode (edit, t1);

            if (n1.cls == "instrument")
            {
                oldId = t1;
                break;
            }

            if (n1.cls == "midiFx")
                for (auto& t2 : targetsOf (edit, n1))
                    if (findRouteNode (edit, t2).cls == "instrument")
                    {
                        oldId = t2, feeder = t1;
                        break;
                    }

            if (oldId.isNotEmpty())
                break;
        }

        if (layer.isNotEmpty())
            oldId = layer, feeder = stack->feeder;

        auto id = addPluginModule (edit, resolved.state, "instrument");

        if (id.isEmpty())
            return resultObj (false, { { "error", "insert failed" } });

        if (auto err = loadModulePlugin (edit, id); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        // preset: the instrument comes with this sound, in the same step.
        // Before the old one goes: a preset that does not load changes nothing
        if (cmd.hasProperty ("preset"))
        {
            auto* mt = findModuleTrack (edit, id);
            auto* plugin = mt != nullptr ? modulePlugin (*mt) : nullptr;

            if (auto err = plugin != nullptr ? applyPreset (ctx, *plugin, cmd.getProperty ("preset", {})) : juce::String ("insert failed"); err.isNotEmpty())
            {
                removePluginModule (edit, id);
                return resultObj (false, { { "error", err } });
            }
        }

        if (oldId.isNotEmpty())
        {
            auto* oldTrack = findModuleTrack (edit, oldId);
            const auto oldName = oldTrack != nullptr && modulePlugin (*oldTrack) != nullptr ? modulePlugin (*oldTrack)->getName() : oldId;
            const auto oldLabel = oldTrack != nullptr ? moduleLabel (*oldTrack) : juce::String();

            // Keys, velocities and level of a layer belong to its place
            if (auto* filter = oldTrack != nullptr ? layerFilterOf (*oldTrack) : nullptr)
                if (auto* next = ensureLayerFilter (*findModuleTrack (edit, id)))
                    next->setSettings (filter->getSettings());

            juce::StringArray outs;

            for (auto& [from, to] : routingEdges (edit))
                if (from == oldId)
                    outs.add (to);

            std::vector<double> levels;

            for (auto& to : outs)
                levels.push_back (edgeLevel (edit, oldId, to));

            removePluginModule (edit, oldId);

            if (auto err = connectNodes (edit, feeder, id); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            for (int i = 0; i < outs.size(); ++i)
                connectNodes (edit, id, outs[i], levels[(size_t) i]);

            if (oldLabel.isNotEmpty())
                setModuleLabel (*findModuleTrack (edit, id), oldLabel);

            auto res = resultObj (true, { { "id", id }, { "instrument", resolved.name },
                                          { "format", resolved.format }, { "uid", resolved.uid }, { "output", outs.joinIntoString (", ") } });
            res.getDynamicObject()->setProperty ("replaced", oldId + " (" + oldName + ")");
            return res;
        }

        if (auto err = connectNodes (edit, trackId, id); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        // Behind the instrument the master chain, if there is one (field test
        // 1b: new instruments ran past EQ and limiter)
        auto out = mainEntry (edit);
        connectNodes (edit, id, out);
        return resultObj (true, { { "id", id }, { "instrument", resolved.name },
                                  { "format", resolved.format }, { "uid", resolved.uid }, { "output", out } });
    }

    // Instrument for a (silent) MIDI track in collect: track -> instrument
    // -> main, as collect action (make collected material audible, no
    // change of kind)
    juce::var opPickInstrument (DawdContext& ctx, const juce::var& cmd)
    {
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto r = addInstrumentToTrack (ctx, trackIndex, cmd);

        if (! (bool) r.getProperty ("ok", false))
            return r;

        auto params = new juce::DynamicObject();
        params->setProperty ("track", trackIndex);
        params->setProperty ("instrument", r.getProperty ("instrument", {}));
        params->setProperty ("id", r.getProperty ("id", {}));

        if (r.hasProperty ("replaced"))
            params->setProperty ("replaced", r.getProperty ("replaced", {}));

        recordNodeAction (ctx, "collect", "pickInstrument", juce::var (params));
        return r;
    }

    juce::var addInstrumentModule (DawdContext& ctx, const juce::String& name, const juce::String& format, const juce::String& uid)
    {
        auto& edit = *ctx.edit;
        auto resolved = resolvePlugin (ctx, name, format, uid);

        if (resolved.error.isNotEmpty())
            return resultObj (false, { { "error", resolved.error } });

        if (resolved.cls != "instrument")
            return resultObj (false, { { "error", "not an instrument: " + resolved.name } });

        auto id = addPluginModule (edit, resolved.state, "instrument");

        if (id.isEmpty())
            return resultObj (false, { { "error", "insert failed" } });

        if (auto err = loadModulePlugin (edit, id); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return resultObj (true, { { "id", id }, { "name", resolved.name }, { "format", resolved.format }, { "uid", resolved.uid } });
    }

    juce::var opAddPlugin (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto name = cmd.getProperty ("name", {}).toString();
        auto format = cmd.getProperty ("format", {}).toString();
        auto uid = cmd.getProperty ("uid", {}).toString();
        auto cls = cmd.getProperty ("class", {}).toString();

        if (cls.isNotEmpty() && ! isValidPluginClass (cls))
            return resultObj (false, { { "error", "class must be midiFx, instrument or audioFx" } });

        auto resolved = resolvePlugin (ctx, name, format, uid);

        if (resolved.error.isNotEmpty())
            return resultObj (false, { { "error", resolved.error } });

        juce::ValueTree pluginState = resolved.state;
        juce::String resolvedFormat = resolved.format, resolvedUid = resolved.uid, defaultCls = resolved.cls;
        name = resolved.name;

        if (cls.isEmpty())
            cls = defaultCls;

        auto plan = planSplice (edit, cmd, cls);

        if (plan.error.isNotEmpty())
            return resultObj (false, { { "error", plan.error } });

        const auto label = cmd.getProperty ("label", {}).toString().trim();

        if (auto err = checkModuleLabel (edit, {}, label); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        auto id = addPluginModule (edit, pluginState, cls);

        if (id.isEmpty())
            return resultObj (false, { { "error", "insert failed" } });

        if (auto err = loadModulePlugin (edit, id); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        // MDA Image (mda.lv2): mode 0.0 (default, "Stereo image adjustment")
        // treats the input as side/mid — a mono signal lands almost only
        // left; L/R stays only from 0.6 (measured 2026-10-29, field test
        // stil-1). dawd starts it at 0.75 (decision 2026-10-29)
        juce::String startNote;

        if (resolvedFormat == "LV2" && resolvedUid == "6d12eb93")
            if (auto* p = findParameter (*modulePlugin (*findModuleTrack (edit, id)), "Mode"))
            {
                p->setNormalisedParameter (0.75f, juce::sendNotification);
                startNote = juce::String::fromUTF8 ("Mode set to 0.75 (left/right in, left/right out) — the plugin's own default 0.0 "
                                                    "treats left as side and right as mid, a mono source would end up on the left");
            }

        if (auto err = applySplice (edit, plan, id); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (label.isNotEmpty())
            setModuleLabel (*findModuleTrack (edit, id), label);

        // Behind a master module the new one belongs to the master chain
        if (plan.at == "master" || (plan.after.isNotEmpty() && isMasterModule (edit, plan.after)))
            markMasterModule (edit, id);

        // Processing at the node (kind process): the module is the action,
        // parameter tweaks are refinement and are only logged.
        // Format and uid are in the record as the loaded resolution.
        auto params = new juce::DynamicObject();
        params->setProperty ("plugin", name);
        params->setProperty ("id", id);
        params->setProperty ("class", cls);
        params->setProperty ("format", resolvedFormat);
        params->setProperty ("uid", resolvedUid);

        if (plan.trackId.isNotEmpty())
        {
            params->setProperty ("track", plan.trackId.substring (1).getIntValue());
            params->setProperty ("at", plan.at);
        }

        if (plan.after.isNotEmpty())
            params->setProperty ("after", plan.after);

        if (plan.at == "master")
            params->setProperty ("at", plan.at);

        if (plan.before.isNotEmpty())
            params->setProperty ("before", plan.before);

        if (cmd.hasProperty ("group"))
        {
            params->setProperty ("group", cmd.getProperty ("group", {}));
            params->setProperty ("at", plan.at);
        }

        recordNodeAction (ctx, "process", "addPlugin", juce::var (params));

        auto res = resultObj (true, { { "id", id }, { "name", name }, { "class", cls },
                                      { "format", resolvedFormat }, { "uid", resolvedUid } });

        if (label.isNotEmpty())
            res.getDynamicObject()->setProperty ("label", label);

        if (startNote.isNotEmpty())
            res.getDynamicObject()->setProperty ("note", startNote);

        return res;
    }

    // Linked instance: copy of a module with the same settings and
    // its own signal (simple mode: the same reverb in two chains at
    // different places); track + at as with addPlugin
    juce::var opLinkPlugin (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto src = cmd.getProperty ("plugin", {}).toString();
        auto* srcTrack = findModuleTrack (edit, src);

        if (srcTrack == nullptr)
            return resultObj (false, { { "error", "no such plugin: " + src } });

        auto cls = findRouteNode (edit, src).cls;
        auto plan = planSplice (edit, cmd, cls);

        if (plan.error.isNotEmpty())
            return resultObj (false, { { "error", plan.error } });

        auto id = linkPluginModule (edit, src);

        if (id.isEmpty())
            return resultObj (false, { { "error", "link failed" } });

        if (auto err = loadModulePlugin (edit, id); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (auto err = applySplice (edit, plan, id); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (plan.at == "master")
            markMasterModule (edit, id);

        auto link = moduleLink (*findModuleTrack (edit, id));

        auto params = new juce::DynamicObject();
        params->setProperty ("plugin", src);
        params->setProperty ("id", id);
        params->setProperty ("link", link);

        if (plan.trackId.isNotEmpty())
        {
            params->setProperty ("track", plan.trackId.substring (1).getIntValue());
            params->setProperty ("at", plan.at);
        }

        if (cmd.hasProperty ("group"))
        {
            params->setProperty ("group", cmd.getProperty ("group", {}));
            params->setProperty ("at", plan.at);
        }

        recordNodeAction (ctx, "process", "linkPlugin", juce::var (params));
        return resultObj (true, { { "id", id }, { "link", link }, { "class", cls } });
    }

    // Set the chain of a track (simple mode): order and content; with
    // group instead of track the own chain of a group (submix)
    juce::var opSetChain (DawdContext& ctx, const juce::var& cmd)
    {
        auto track = (int) (double) cmd.getProperty ("track", -1.0);
        const auto group = cmd.getProperty ("group", {}).toString();
        juce::StringArray plugins;

        if (auto* arr = cmd.getProperty ("plugins", {}).getArray())
            for (auto& p : *arr)
                plugins.add (p.toString());
        else
            return resultObj (false, { { "error", "plugins must be a list" } });

        if (cmd.hasProperty ("group") && findGroupTrack (*ctx.edit, group) == nullptr)
            return resultObj (false, { { "error", "no such group: " + group } });

        if (auto err = cmd.hasProperty ("group") ? setNodeChain (*ctx.edit, group, plugins)
                                                 : setTrackChain (*ctx.edit, track, plugins); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        auto params = new juce::DynamicObject();

        if (cmd.hasProperty ("group"))
            params->setProperty ("group", group);
        else
            params->setProperty ("track", track);

        params->setProperty ("plugins", cmd.getProperty ("plugins", {}));
        recordNodeAction (ctx, "process", "setChain", juce::var (params));

        if (cmd.hasProperty ("group"))
            return resultObj (true, { { "group", group }, { "plugins", cmd.getProperty ("plugins", {}) } });

        return resultObj (true, { { "track", track }, { "plugins", cmd.getProperty ("plugins", {}) } });
    }

    // Name a module: {plugin, name} ("" deletes the name) — the name
    // tells equal plugins apart ("Drums-Limiter", "Bass-Limiter") and
    // works everywhere as address instead of the id. Refinement: undo, no
    // node action.
    juce::var opRenamePlugin (DawdContext& ctx, const juce::var& cmd)
    {
        auto ref = cmd.getProperty ("plugin", {}).toString();
        auto* m = findModuleTrack (*ctx.edit, ref);

        if (m == nullptr)
            return resultObj (false, { { "error", "no such plugin: " + ref } });

        if (! cmd.hasProperty ("name"))
            return resultObj (false, { { "error", "need name (\"\" removes it)" } });

        auto id = moduleIdFor (*ctx.edit, ref);
        auto name = cmd.getProperty ("name", {}).toString().trim();

        if (auto err = checkModuleLabel (*ctx.edit, id, name); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        setModuleLabel (*m, name);
        saveCurrentEdit (ctx);
        auto* p = modulePlugin (*m);
        return resultObj (true, { { "plugin", id }, { "label", name.isEmpty() ? juce::var() : juce::var (name) },
                                  { "pluginName", p != nullptr ? pluginDisplayName (*p) : juce::String() } });
    }

    // Own interface of a module (editor of the plugin) in a window
    // on the desktop: {plugin, open?, x?, y?} — without open toggle, x/y
    // put the window there. Opening and closing without a change are
    // no change to the song: no undo, no node action, no
    // auto-branch, read-only in the registry. If the plugin state
    // changed in the editor, closing books a coalesced
    // process action pluginWindow with undo and auto-branch (executeOp
    // prepares that, answer changed: true). The position applies per module in the
    // project (windows.json).
    juce::var opPluginWindow (DawdContext& ctx, const juce::var& cmd)
    {
        auto ref = cmd.getProperty ("plugin", {}).toString();
        auto* m = findModuleTrack (*ctx.edit, ref);
        auto* araClip = m == nullptr ? findAraClip (*ctx.edit, ref) : nullptr;   // editor of a clip ("a12", Ara.h)
        auto* p = m != nullptr ? modulePlugin (*m) : araClip != nullptr ? findAraPlugin (*ctx.edit, ref) : nullptr;

        if (p == nullptr && araClip != nullptr)
            return resultObj (false, { { "error", araProblem (*araClip) } });

        if (p == nullptr)
            return resultObj (false, { { "error", "no such plugin: " + ref } });

        auto id = araClip != nullptr ? ref : moduleIdFor (*ctx.edit, ref);
        const bool open = cmd.hasProperty ("open") ? (bool) cmd.getProperty ("open", false) : ! pluginWindowOpen (*p);
        std::optional<juce::Point<int>> at;
        bool changed = false;

        if (cmd.hasProperty ("x") || cmd.hasProperty ("y"))
        {
            auto x = cmd.getProperty ("x", {}), y = cmd.getProperty ("y", {});

            if (! (x.isInt() || x.isInt64() || x.isDouble()) || ! (y.isInt() || y.isInt64() || y.isDouble()))
                return resultObj (false, { { "error", "need x and y (screen pixels)" } });

            if (! open)
                return resultObj (false, { { "error", "x and y place an open window (open: true)" } });

            at = juce::Point<int> (juce::roundToInt ((double) x), juce::roundToInt ((double) y));
        }

        if (open)
        {
            if (auto err = openPluginWindow (ctx, id, at); err.isNotEmpty())
                return resultObj (false, { { "error", err } });
        }
        else
        {
            changed = closePluginWindow (ctx, id);
        }

        auto res = resultObj (true, { { "plugin", id }, { "open", pluginWindowOpen (*p) } });

        if (changed)
            res.getDynamicObject()->setProperty ("changed", true);

        if (auto pos = pluginWindowPosition (ctx, id))
        {
            res.getDynamicObject()->setProperty ("x", pos->x);
            res.getDynamicObject()->setProperty ("y", pos->y);
        }

        if (ctx.windows->simulated)
            res.getDynamicObject()->setProperty ("simulated", true);

        return res;
    }

    // Plugin sandbox (phase 3): {plugin} reloads a module whose host process
    // is gone (crash, hang, block list) with the last state and
    // lifts the block for the plugin. If the host is running, only the block.
    // Not part of the song (no version, no undo).
    juce::var opReloadPlugin (DawdContext& ctx, const juce::var& cmd)
    {
        auto ref = cmd.getProperty ("plugin", {}).toString();
        auto* m = findModuleTrack (*ctx.edit, ref);
        auto* p = m != nullptr ? modulePlugin (*m) : nullptr;

        if (p == nullptr)
            return resultObj (false, { { "error", "no such plugin: " + ref } });

        if (auto err = reloadSandboxedPlugin (*p); err.isNotEmpty())
            return resultObj (false, { { "error", err }, { "sandbox", sandboxInfo (*p) } });

        return resultObj (true, { { "plugin", moduleIdFor (*ctx.edit, ref) }, { "sandbox", sandboxInfo (*p) } });
    }

    // Plugin sandbox (phase 3): {plugin, mode?} — how dawd hosts this plugin,
    // per plugin (all modules with it), in <config>/plugin-hosting.json:
    // plugin (default: all instances of the plugin in one host process),
    // single (one process per instance), dawd (in the process of dawd). Applies when
    // the plugin is loaded again (open project, switch node, undo).
    juce::var opPluginHosting (DawdContext& ctx, const juce::var& cmd)
    {
        auto ref = cmd.getProperty ("plugin", {}).toString();
        auto* m = findModuleTrack (*ctx.edit, ref);
        auto* p = m != nullptr ? modulePlugin (*m) : nullptr;

        if (p == nullptr)
            return resultObj (false, { { "error", "no such plugin: " + ref } });

        if (! pluginSandboxRequested())
            return resultObj (false, { { "error", "the plugin sandbox is off (UNIDAW_PLUGIN_SANDBOX=0)" } });

        if (cmd.hasProperty ("mode"))
            if (auto err = setPluginHostingMode (*p, cmd.getProperty ("mode", {}).toString()); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

        auto mode = pluginHostingMode (*p);

        if (mode.isEmpty())
            return resultObj (false, { { "error", setPluginHostingMode (*p, "?") } });

        auto sb = sandboxInfo (*p);
        const auto now = sb.isVoid() ? juce::String ("dawd") : sb.getProperty ("group", {}).toString();
        auto res = resultObj (true, { { "plugin", moduleIdFor (*ctx.edit, ref) }, { "name", p->getName() },
                                      { "mode", mode }, { "running", now } });

        if (now != mode)
            res.getDynamicObject()->setProperty ("note", "takes effect when the plugin is loaded again "
                                                         "(open the project again or switch node)");

        return res;
    }

    // Only with --window-sim (test suite): {plugin, param, value 0..1} turns
    // a control in the simulated editor, like the interface of the plugin —
    // no op change, closing the window books it
    juce::var opPluginWindowSim (DawdContext& ctx, const juce::var& cmd)
    {
        auto v = cmd.getProperty ("value", {});

        if (! (v.isInt() || v.isInt64() || v.isDouble()))
            return resultObj (false, { { "error", "need param and value (0..1)" } });

        auto id = cmd.getProperty ("plugin", {}).toString();   // name -> id is done by executeOp

        if (auto err = turnSimulatedKnob (ctx, id, cmd.getProperty ("param", {}).toString(), (double) v); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return resultObj (true, { { "plugin", id } });
    }

    juce::var opRemovePlugin (DawdContext& ctx, const juce::var& cmd)
    {
        auto id = cmd.getProperty ("plugin", {}).toString();
        auto* m = findModuleTrack (*ctx.edit, id);

        if (m == nullptr)
            return resultObj (false, { { "error", "no such plugin: " + id } });

        // Instrument layers: a layer goes with its effects, the others play on;
        // without the sum they would run past the fader of the track
        for (auto& stack : layerStacks (*ctx.edit))
            if (const auto mid = moduleIdFor (*ctx.edit, id); stack.layers.size() > 1)
            {
                if (stack.ids().contains (mid))
                    return opRemoveLayer (ctx, cmd);

                if (stack.sum == mid)
                    return resultObj (false, { { "error", mid + " sums the layers " + stack.ids().joinIntoString (", ")
                                                          + juce::String::fromUTF8 (" — removeLayer {plugin} takes one of them out") } });
            }

        auto* p = modulePlugin (*m);
        auto name = p != nullptr ? pluginDisplayName (*p) : m->getName();

        // Close the chain: every predecessor to every successor (field test
        // 1e: reverb at the end of the drums chain removed — the drums were
        // then no longer connected to main and were silent, without warning)
        std::vector<std::pair<juce::String, double>> ins, outs;

        for (auto& [from, to] : routingEdges (*ctx.edit))
        {
            if (to == id)
                ins.push_back ({ from, edgeLevel (*ctx.edit, from, to) });

            if (from == id)
                outs.push_back ({ to, edgeLevel (*ctx.edit, from, to) });
        }

        removePluginModule (*ctx.edit, id);
        juce::Array<juce::var> bridged;
        juce::StringArray warnings;

        for (auto& [from, inLevel] : ins)
            for (auto& [to, outLevel] : outs)
            {
                const auto err = connectNodes (*ctx.edit, from, to, juce::jlimit (0.0, 1.0, inLevel * outLevel));

                if (err.isEmpty())
                    bridged.add (from + juce::String::fromUTF8 (" → ") + to);
                else if (err != "already connected")
                    warnings.add (from + " can not go to " + to + " (" + err + ")");
            }

        for (auto& [from, inLevel] : ins)
        {
            bool goes = false;

            for (auto& [f, t] : routingEdges (*ctx.edit))
                goes = goes || f == from;

            if (! goes)
                warnings.add (from + juce::String::fromUTF8 (" has no output now — it is silent until you connect it (connect {from, to})"));
        }

        auto params = new juce::DynamicObject();
        params->setProperty ("plugin", id);
        params->setProperty ("name", name);
        recordNodeAction (ctx, "process", "removePlugin", juce::var (params));

        auto res = resultObj (true, { { "plugin", id }, { "name", name } });

        if (! bridged.isEmpty())
            res.getDynamicObject()->setProperty ("reconnected", bridged);

        if (! warnings.isEmpty())
            res.getDynamicObject()->setProperty ("warning", warnings.joinIntoString ("; "));

        return res;
    }

    juce::var opConnect (DawdContext& ctx, const juce::var& cmd)
    {
        auto from = cmd.getProperty ("from", {}).toString();
        auto to = cmd.getProperty ("to", {}).toString();
        auto feedback = (bool) cmd.getProperty ("feedback", false);

        // Feedback edge: default 50 % and smallest delay (one block)
        auto level = (double) cmd.getProperty ("level", feedback ? 0.5 : 1.0);
        auto delayMs = (double) cmd.getProperty ("delayMs", 0.0);

        auto asSend = (bool) cmd.getProperty ("send", false);

        // Sidechain edge: key into the second input of the module (no level)
        if ((bool) cmd.getProperty ("sidechain", false))
        {
            if (auto err = connectSidechain (*ctx.edit, from, to); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            auto params = new juce::DynamicObject();
            params->setProperty ("from", from);
            params->setProperty ("to", to);
            params->setProperty ("sidechain", true);
            recordNodeAction (ctx, "process", "connect", juce::var (params));
            return resultObj (true, { { "from", from }, { "to", to }, { "sidechain", true } });
        }

        // If main has a master chain, everything that does not itself belong
        // to it runs into its input — like new tracks and setChain
        // (field test 1l: the reverb return on main bypassed the limiter)
        juce::String note;

        if (! feedback && to == "main")
        {
            const auto entry = mainEntry (*ctx.edit);
            const auto fromId = moduleIdFor (*ctx.edit, from);

            if (entry != "main" && ! (fromId.isNotEmpty() && isMasterModule (*ctx.edit, fromId)))
            {
                auto* head = findModuleTrack (*ctx.edit, entry);
                auto* plugin = head != nullptr ? modulePlugin (*head) : nullptr;
                auto name = head != nullptr ? moduleLabel (*head) : juce::String();

                if (name.isEmpty() && plugin != nullptr)
                    name = pluginDisplayName (*plugin);

                to = entry;
                note = "main has a master chain: connected into its input " + entry + (name.isNotEmpty() ? " (" + name + ")" : juce::String());
            }
        }

        auto err = feedback ? connectFeedback (*ctx.edit, from, to, level, delayMs)
                            : connectNodes (*ctx.edit, from, to, level, asSend);

        if (err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        auto params = new juce::DynamicObject();
        params->setProperty ("from", from);
        params->setProperty ("to", to);
        params->setProperty ("level", level);

        if (feedback)
        {
            params->setProperty ("feedback", true);
            params->setProperty ("delayMs", delayMs);
        }

        if (asSend)
            params->setProperty ("send", true);

        recordNodeAction (ctx, "process", "connect", juce::var (params));

        auto res = resultObj (true, { { "from", from }, { "to", to }, { "level", level },
                                      { "feedback", feedback } });

        if (note.isNotEmpty())
            res.getDynamicObject()->setProperty ("note", note);

        return res;
    }

    // Level of an edge (linear 0..1) — refinement like setParameter: only
    // logged, no node action
    juce::var opSetEdge (DawdContext& ctx, const juce::var& cmd)
    {
        auto from = cmd.getProperty ("from", {}).toString();
        auto to = cmd.getProperty ("to", {}).toString();

        if ((bool) cmd.getProperty ("feedback", false))
        {
            if (auto err = setFeedback (*ctx.edit, from, to, cmd.getProperty ("level", {}),
                                        cmd.getProperty ("delayMs", {})); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            return resultObj (true, { { "from", from }, { "to", to }, { "feedback", true } });
        }

        auto level = (double) cmd.getProperty ("level", -1.0);

        if (auto err = setEdgeLevel (*ctx.edit, from, to, level); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return resultObj (true, { { "from", from }, { "to", to },
                                  { "level", edgeLevel (*ctx.edit, from, to) } });
    }

    // Dry/wet of a module (0..1) — refinement, only logged
    juce::var opSetWet (DawdContext& ctx, const juce::var& cmd)
    {
        auto id = cmd.getProperty ("plugin", {}).toString();
        auto wet = (double) cmd.getProperty ("wet", -1.0);

        if (auto err = setModuleWet (*ctx.edit, id, wet); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return resultObj (true, { { "plugin", id }, { "wet", moduleWet (*findModuleTrack (*ctx.edit, id)) } });
    }

    juce::var opDisconnect (DawdContext& ctx, const juce::var& cmd)
    {
        auto from = cmd.getProperty ("from", {}).toString();
        auto to = cmd.getProperty ("to", {}).toString();
        auto feedback = (bool) cmd.getProperty ("feedback", false);
        auto sidechain = (bool) cmd.getProperty ("sidechain", false);

        auto err = sidechain ? disconnectSidechain (*ctx.edit, from, to)
                 : feedback  ? disconnectFeedback (*ctx.edit, from, to)
                             : disconnectNodes (*ctx.edit, from, to);

        if (err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        auto params = new juce::DynamicObject();
        params->setProperty ("from", from);
        params->setProperty ("to", to);

        if (feedback)
            params->setProperty ("feedback", true);

        if (sidechain)
            params->setProperty ("sidechain", true);
        recordNodeAction (ctx, "process", "disconnect", juce::var (params));

        return resultObj (true, { { "from", from }, { "to", to } });
    }

    juce::var opRouting (DawdContext& ctx, const juce::var& cmd)
    {
        const auto compact = (bool) cmd.getProperty ("compact", false), reasons = (bool) cmd.getProperty ("reasons", false);
        const MatrixCells cells (cmd.getProperty ("matrix", {}));
        auto r = routingState (*ctx.edit, compact, reasons, cells);
        addInputRouting (ctx, r, compact, reasons, cells);   // inputs as rows (in:<name> -> track)
        return r;
    }

    // Set parameters: name + value (normalized 0..1) or name + real (in the
    // unit of the parameter, e.g. Hz/dB), or several at once with
    // values {name: 0..1} or reals {name: real}; settings (4OSC:
    // waveform, filter type, effects on/off) via settings {name: value} or
    // name + value. Check everything first, then set. Linked instances follow.
    juce::var opSetParameter (DawdContext& ctx, const juce::var& cmd)
    {
        juce::String id;
        auto* plugin = pluginFor (ctx, cmd, id);

        if (plugin == nullptr)
            return resultObj (false, { { "error", "no such plugin: " + id } });

        struct Change { te::AutomatableParameter* param = nullptr; const PluginSetting* setting = nullptr; float value = 0.0f; bool real = false; juce::var settingValue; };
        std::vector<Change> changes;
        auto settings = pluginSettings (*plugin);

        auto findSetting = [&] (const juce::String& n) -> const PluginSetting*
        {
            for (auto& st : settings)
                if (st.name == n)
                    return &st;

            return nullptr;
        };

        auto add = [&] (const juce::String& name, const juce::var& v, bool real) -> juce::String
        {
            if (auto* st = findSetting (name))
            {
                Change c;
                c.setting = st;

                if (auto err = checkSetting (*st, v, c.settingValue); err.isNotEmpty())
                    return err;

                changes.push_back (c);
                return {};
            }

            auto* p = findParameter (*plugin, name);

            if (p == nullptr)
                return "no such parameter: " + name + " (see listParameters)";

            // Display text ("1.2 kHz", "-6 dB", "Saw") — the way for external
            // plugins whose values only come as 0..1
            if (v.isString())
            {
                float n = 0.0f;

                if (auto e = valueForText (*p, v.toString(), n); e.isNotEmpty())
                    return name + ": " + e;

                changes.push_back ({ p, nullptr, n, false, {} });
                return {};
            }

            if (! (v.isInt() || v.isDouble() || v.isInt64()))
                return name + ": value must be a number";

            auto x = (double) v;

            // real = number in the displayed unit, via the display text
            // also for plugins with internal 0..1 (field test 1d)
            if (real)
            {
                float n = 0.0f;

                if (auto e = valueForReal (*p, x, n); e.isNotEmpty())
                    return name + ": " + e;

                changes.push_back ({ p, nullptr, n, false, {} });
                return {};
            }

            if (x < 0.0 || x > 1.0)
                return name + juce::String::fromUTF8 (": value must be 0..1 (normalised) — use real for the displayed unit, or text");

            changes.push_back ({ p, nullptr, (float) x, false, {} });
            return {};
        };

        juce::String err;

        if (cmd.hasProperty ("name"))
        {
            auto name = cmd.getProperty ("name", {}).toString();

            if (cmd.hasProperty ("text"))
                err = add (name, cmd.getProperty ("text", {}).toString(), false);
            else if (cmd.hasProperty ("real"))
                err = add (name, cmd.getProperty ("real", {}), true);
            else if (cmd.hasProperty ("value"))
                err = add (name, cmd.getProperty ("value", {}), false);
            else
                err = "need value (0..1) or real";
        }

        for (auto [key, real] : { std::pair<const char*, bool> { "values", false }, { "reals", true }, { "settings", false }, { "texts", false } })
            if (auto* obj = cmd.getProperty (key, {}).getDynamicObject(); obj != nullptr && err.isEmpty())
                for (auto& prop : obj->getProperties())
                    if ((err = add (prop.name.toString(), juce::String (key) == "texts" ? juce::var (prop.value.toString()) : prop.value, real)).isNotEmpty())
                        break;

        if (err.isEmpty() && changes.empty())
            err = juce::String::fromUTF8 ("nothing to set — name + value | name + real | name + text | values {} | reals {} | texts {} | settings {}");

        if (err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        juce::Array<juce::var> done, linked;
        auto linkedPlugins = linkedModules (*ctx.edit, id);

        for (auto& c : changes)
        {
            if (c.setting != nullptr)
            {
                c.setting->set (c.settingValue);

                for (auto* m : linkedPlugins)
                    if (auto* lp = modulePlugin (*m))
                        for (auto& st : pluginSettings (*lp))
                            if (st.name == c.setting->name)
                                st.set (c.settingValue);

                done.add (settingVar (*c.setting));
                continue;
            }

            auto label = parameterLabel (*plugin, *c.param);

            if (c.real)
                c.param->setParameter (c.value, juce::sendNotification);
            else
                c.param->setNormalisedParameter (c.value, juce::sendNotification);

            for (auto* m : linkedPlugins)
                if (auto* lp = modulePlugin (*m))
                    if (auto* q = findParameter (*lp, label))
                    {
                        if (c.real)
                            q->setParameter (c.value, juce::sendNotification);
                        else
                            q->setNormalisedParameter (c.value, juce::sendNotification);
                    }

            done.add (parameterVar (*plugin, *c.param, plugin->getAutomatableParameters().indexOf (c.param)));
        }

        for (auto* m : linkedPlugins)
            linked.add ("p" + m->state.getProperty ("dawdModule").toString());

        auto res = resultObj (true, { { "plugin", id }, { "set", done }, { "linked", linked } });

        // Single parameter: name/value as before at the top of the answer
        if (done.size() == 1)
        {
            res.getDynamicObject()->setProperty ("name", done[0].getProperty ("name", {}));
            res.getDynamicObject()->setProperty ("value", done[0].getProperty ("value", {}));
        }

        return res;
    }

    juce::var opListParameters (DawdContext& ctx, const juce::var& cmd)
    {
        juce::String id;
        auto* plugin = pluginFor (ctx, cmd, id);

        if (plugin == nullptr)
            return resultObj (false, { { "error", "no such plugin: " + id } });

        juce::Array<juce::var> params, settings;
        int i = 0;
        const int samples = (int) cmd.getProperty ("samples", 0);   // curve per parameter (profile)

        // Measured effect per parameter, if there is a profile
        juce::String fmt = "builtin", uid = plugin->getPluginType();

        if (auto* ep = dynamic_cast<te::ExternalPlugin*> (plugin))
            fmt = ep->desc.pluginFormatName, uid = juce::String::toHexString (ep->desc.uniqueId);

        auto measured = loadProfile (profileSlug (fmt, uid)).getProperty ("measured", {}).getProperty ("parameters", {});

        // Filter and limit as with pluginInfo — Surge XT has over 700
        // parameters, unfiltered that blows any context
        const ParamQuery query (*plugin, cmd);
        const int limit = juce::jlimit (1, 1000, (int) cmd.getProperty ("limit", 80));
        int total = 0, matched = 0;

        for (auto* p : plugin->getAutomatableParameters())
        {
            const int index = i++;
            ++total;
            auto label = parameterLabel (*plugin, *p);

            if (! query.matches (*p) || ++matched > limit)
                continue;

            auto v = parameterVar (*plugin, *p, index);

            if (auto m = measuredFor (measured, label); m.isObject())
            {
                v.getDynamicObject()->setProperty ("does", m.getProperty ("summary", {}));

                if (m.hasProperty ("needs"))
                    v.getDynamicObject()->setProperty ("needs", m.getProperty ("needs", {}));
            }

            if (samples > 0)
                if (auto shape = parameterShape (*p, samples); auto* so = shape.getDynamicObject())
                    for (auto& prop : so->getProperties())
                        v.getDynamicObject()->setProperty (prop.name, prop.value);

            params.add (v);
        }

        for (auto& st : pluginSettings (*plugin))
            settings.add (settingVar (st));

        auto res = resultObj (true, { { "plugin", id }, { "pluginName", pluginDisplayName (*plugin) },
                                      { "parameterCount", total }, { "parameters", params } });

        if (matched > limit)
            res.getDynamicObject()->setProperty ("parametersTruncated", juce::String (matched - limit) + juce::String::fromUTF8 (" more — narrow with paramQuery or raise limit"));

        if (auto n = query.noteFor (matched); n.isNotEmpty())
            res.getDynamicObject()->setProperty ("note", n);

        if (! settings.isEmpty())
            res.getDynamicObject()->setProperty ("settings", settings);

        if (auto matrix = modMatrixOf (*plugin))
            res.getDynamicObject()->setProperty ("modulation", modulationVar (*plugin, *matrix));

        if (auto* synth = dynamic_cast<ModularPlugin*> (plugin))
            res.getDynamicObject()->setProperty ("patch", synth->patchVar());

        if (auto* grains = dynamic_cast<ScreePlugin*> (plugin))
            res.getDynamicObject()->setProperty ("sample", grains->sampleVar());

        if (auto* external = dynamic_cast<ExternalMidiPlugin*> (plugin))
            res.getDynamicObject()->setProperty ("externalMidi", external->status());

        return res;
    }

    // Names of the controllers of an external device (External MIDI module):
    // names {"74": "Cutoff"} adds or changes, "" or null removes, clear: true
    // drops the others. plugin = the module, or track = the one it plays.
    juce::var opSetControllerNames (DawdContext& ctx, const juce::var& cmd)
    {
        auto fail = [] (const juce::String& e) { return resultObj (false, { { "error", e } }); };
        juce::String id;
        ExternalMidiPlugin* external = nullptr;

        if (cmd.hasProperty ("plugin"))
        {
            auto* plugin = pluginFor (ctx, cmd, id);

            if (plugin == nullptr)
                return fail ("no such plugin: " + id);

            external = dynamic_cast<ExternalMidiPlugin*> (plugin);

            if (external == nullptr)
                return fail ("controller names belong to an External MIDI module (" + id + " is " + plugin->getName() + ")");
        }
        else
        {
            auto tracks = userTracks (*ctx.edit);
            const auto ti = (int) (double) cmd.getProperty ("track", -1.0);

            if (ti < 0 || ti >= tracks.size())
                return fail ("need plugin (an External MIDI module) or track");

            external = externalMidiOf (*ctx.edit, *tracks[ti], &id);

            if (external == nullptr)
                return fail ("track \"" + tracks[ti]->getName() + "\" plays no External MIDI module (pickInstrument {track, instrument: 'External MIDI'})");
        }

        const bool clear = (bool) cmd.getProperty ("clear", false);
        auto* in = cmd.getProperty ("names", {}).getDynamicObject();

        if (in == nullptr && ! clear)
            return fail ("need names: {\"<CC number>\": \"<name>\"} (\"\" removes one) or clear: true");

        auto names = clear ? std::map<int, juce::String>() : external->controllerNames();

        if (in != nullptr)
            for (auto& p : in->getProperties())
            {
                const auto key = p.name.toString();
                const auto name = p.value.toString().trim();
                const int cc = key.getIntValue();

                if (key.isEmpty() || ! key.containsOnly ("0123456789") || cc > 127)
                    return fail ("controller " + key + ": must be a CC number 0..127");

                if (name.isEmpty())
                {
                    names.erase (cc);
                    continue;
                }

                if (! p.value.isString() || name.length() > 32)
                    return fail ("CC " + key + ": the name must be a text of at most 32 characters");

                // A name is an address in setControllers
                if (name.containsOnly ("0123456789") || name.equalsIgnoreCase ("pitchBend"))
                    return fail ("CC " + key + ": \"" + name + "\" can not be a name (a number and pitchBend mean a controller already)");

                names[cc] = name;
            }

        for (auto a = names.begin(); a != names.end(); ++a)
            for (auto b = std::next (a); b != names.end(); ++b)
                if (a->second.equalsIgnoreCase (b->second))
                    return fail ("CC " + juce::String (a->first) + " and CC " + juce::String (b->first) + " would both be \"" + b->second + "\"");

        external->setControllerNames (names);

        // Linked instances play the same device
        for (auto* m : linkedModules (*ctx.edit, id))
            if (auto* other = dynamic_cast<ExternalMidiPlugin*> (modulePlugin (*m)))
                other->setControllerNames (names);

        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("plugin", id);
        params->setProperty ("count", (int) names.size());
        recordNodeAction (ctx, "process", "setControllerNames", juce::var (params), {}, true);

        auto r = resultObj (true, { { "plugin", id }, { "names", external->status().getProperty ("controllers", juce::var (new juce::DynamicObject())) } });
        return r;
    }

    // Mod matrix of an instrument (setModulation, ModMatrix.h): a source (LFO,
    // envelope, MPE, note, velocity, CC) moves a voice parameter per note —
    // pitch envelope = env1 on Tune 1. depth -1..1 is the share of the
    // target's range at full source; real is the same in the target's unit
    // (linear targets only). The routes sit in the plugin state, so undo,
    // presets, recipes and treeOpen carry them.
    juce::var opSetModulation (DawdContext& ctx, const juce::var& cmd)
    {
        auto fail = [] (const juce::String& e) { return resultObj (false, { { "error", e } }); };
        juce::String id;
        auto* plugin = pluginFor (ctx, cmd, id);

        if (plugin == nullptr)
            return fail ("no such plugin: " + id);

        auto matrix = modMatrixOf (*plugin);

        if (matrix == nullptr)
            return fail ("setModulation: only the 4OSC and the modular synths have a mod matrix (" + plugin->getName() + " has none)");

        // One route as fields or several as routes: [{target, source, depth | real | clear}]
        juce::Array<juce::var> in;

        if (auto* arr = cmd.getProperty ("routes", {}).getArray())
            in.addArray (*arr);
        else
            in.add (cmd);

        if (in.isEmpty())
            return fail ("routes is empty");

        juce::String sourceHint;

        for (auto& s : matrix->sources())
            sourceHint << s.id << ", ";

        sourceHint << "cc0..cc127";
        const auto isNumber = [] (const juce::var& v) { return v.isInt() || v.isDouble() || v.isInt64(); };

        struct Change { te::AutomatableParameter* param; juce::String source; double depth; bool clear; };
        std::vector<Change> changes;

        for (auto& r : in)
        {
            auto target = r.getProperty ("target", {}).toString();
            auto source = r.getProperty ("source", {}).toString();

            if (target.isEmpty() || source.isEmpty())
                return fail ("need target (parameter name) and source (" + sourceHint + ")");

            auto* p = findParameter (*plugin, target);

            if (p == nullptr || ! matrix->isTarget (*p))
                return fail ("not a modulation target: " + target + " (see listParameters modulation.targets)");

            if (! matrix->hasSource (source))
                return fail ("no such source: " + source + " (" + sourceHint + ")");

            if ((bool) r.getProperty ("clear", false))
            {
                changes.push_back ({ p, source, 0.0, true });
                continue;
            }

            double depth = 0.0;
            auto label = parameterLabel (*plugin, *p);

            if (r.hasProperty ("real"))
            {
                auto real = r.getProperty ("real", {});

                if (! isNumber (real))
                    return fail (label + ": real must be a number");

                if (modRealUnit (*p).isEmpty())
                    return fail (label + juce::String::fromUTF8 (": real only on a linear range with a unit — use depth (-1..1, share of the range)"));

                depth = (double) real / (p->valueRange.end - p->valueRange.start);
            }
            else if (r.hasProperty ("depth"))
            {
                auto d = r.getProperty ("depth", {});

                if (! isNumber (d))
                    return fail (label + ": depth must be a number (-1..1)");

                depth = (double) d;
            }
            else
                return fail (label + ": need depth (-1..1), real (in the unit of the target) or clear: true");

            if (depth < -1.0 || depth > 1.0)
                return fail (label + ": depth must be -1..1 (is " + juce::String (depth, 3) + ")");

            changes.push_back ({ p, source, depth, false });
        }

        const auto apply = [&] (te::Plugin& to, ModMatrix& m)
        {
            for (auto& c : changes)
                if (auto* p = &to == plugin ? c.param : findParameter (to, parameterLabel (*plugin, *c.param)))
                {
                    if (c.clear) m.clear (*p, c.source);
                    else m.set (*p, c.source, c.depth);
                }

            m.save();
        };

        apply (*plugin, *matrix);
        juce::Array<juce::var> linkedIds;

        for (auto* mt : linkedModules (*ctx.edit, id))
        {
            if (auto* other = modulePlugin (*mt))
                if (auto m = modMatrixOf (*other))
                    apply (*other, *m);

            linkedIds.add ("p" + mt->state.getProperty ("dawdModule").toString());
        }

        return resultObj (true, { { "plugin", id }, { "modulation", modulationVar (*plugin, *matrix) }, { "linked", linkedIds } });
    }

    // Cables between the modules inside a modular instrument (Modular.h):
    // from an output to an input, level in % (-100..100, below 0 upside down).
    // One as fields or several as cables: [...]; reset: true first puts the
    // cables of a new module back. Any connection is allowed, also backwards.
    // swap + with: another module takes the place of one (ModularPlugin::swapModule).
    juce::var opSetCable (DawdContext& ctx, const juce::var& cmd)
    {
        auto fail = [] (const juce::String& e) { return resultObj (false, { { "error", e } }); };
        juce::String id;
        auto* plugin = pluginFor (ctx, cmd, id);

        if (plugin == nullptr)
            return fail ("no such plugin: " + id);

        auto* synth = dynamic_cast<ModularPlugin*> (plugin);

        if (synth == nullptr)
            return fail ("setCable: only a modular synth has cables inside (" + plugin->getName() + " has none); between modules of the song use connect");

        if (cmd.hasProperty ("swap") || cmd.hasProperty ("with"))
        {
            // Only modules with a sound: envelopes and LFOs have no cables, Amp stays
            const auto outputs = synth->rack().outputs();
            std::array<std::string, 2> names;
            juce::StringArray all;

            for (auto& n : outputs)
                all.add (juce::String (n));

            for (size_t i = 0; i < 2; ++i)
            {
                const auto name = cmd.getProperty (i == 0 ? "swap" : "with", {}).toString();
                const int at = all.indexOf (name.trim(), true);

                if (at < 0)
                    return fail (juce::String (i == 0 ? "swap" : "with") + ": no such module: " + name + " (" + all.joinIntoString (", ") + ")");

                names[i] = outputs[(size_t) at];
            }

            if (names[0] == names[1])
                return fail ("swap and with are the same module");

            const auto plugged = synth->cables();

            if (std::none_of (plugged.begin(), plugged.end(), [&] (auto& c) { return c.from == names[0]; }))
                return fail (juce::String (names[0]) + " is not plugged in, so there is no place to take");

            if (std::any_of (plugged.begin(), plugged.end(), [&] (auto& c) { return c.from == names[1]; }))
                return fail (juce::String (names[1]) + " is plugged in already; pull its cables first");

            const auto listens = [&] (const std::string& n)
            {
                for (auto& slot : synth->rack().slots)
                    if (slot.name == n)
                        return ! slot.kind.inputs.empty();

                return false;
            };

            if (listens (names[0]) != listens (names[1]))
                return fail (juce::String (names[0]) + " and " + juce::String (names[1]) + " cannot swap: one makes the sound, the other changes it");

            const auto left = synth->swapModule (names[0], names[1]);
            juce::Array<juce::var> linkedIds;

            for (auto* mt : linkedModules (*ctx.edit, id))
            {
                if (auto* other = dynamic_cast<ModularPlugin*> (modulePlugin (*mt)))
                    other->swapModule (names[0], names[1]);

                linkedIds.add ("p" + mt->state.getProperty ("dawdModule").toString());
            }

            auto res = resultObj (true, { { "plugin", id }, { "patch", synth->patchVar() }, { "linked", linkedIds } });

            if (! left.isEmpty())
                res.getDynamicObject()->setProperty ("note", juce::String (names[1]) + " has no place for: " + left.joinIntoString (", "));

            return res;
        }

        const bool reset = (bool) cmd.getProperty ("reset", false);
        juce::Array<juce::var> in;

        if (auto* arr = cmd.getProperty ("cables", {}).getArray())
            in.addArray (*arr);
        else if (cmd.hasProperty ("from") || cmd.hasProperty ("to") || ! reset)
            in.add (cmd);

        if (in.isEmpty() && ! reset)
            return fail ("cables is empty");

        // The name as the rack writes it
        const auto known = [] (const std::vector<std::string>& names, const juce::String& name)
        {
            for (auto& n : names)
                if (name.trim().equalsIgnoreCase (juce::String (n)))
                    return n;

            return std::string();
        };
        const auto list = [] (const std::vector<std::string>& names)
        {
            juce::StringArray all;

            for (auto& n : names)
                all.add (juce::String (n));

            return all.joinIntoString (", ");
        };

        const auto outputs = synth->rack().outputs(), inputs = synth->rack().inputs();
        auto cables = reset ? synth->rack().cables : synth->cables();

        for (auto& c : in)
        {
            const auto fromName = c.getProperty ("from", {}).toString(), toName = c.getProperty ("to", {}).toString();
            const auto from = known (outputs, fromName), to = known (inputs, toName);

            if (from.empty())
                return fail ("from: no such output: " + fromName + " (" + list (outputs) + ")");

            if (to.empty())
                return fail ("to: no such input: " + toName + " (" + list (inputs) + ")");

            const auto level = c.getProperty ("level", 100.0);

            if (! (level.isInt() || level.isDouble() || level.isInt64()) || std::abs ((double) level) > 100.0)
                return fail (juce::String (from) + " > " + juce::String (to) + ": level must be -100..100 %");

            auto at = std::find_if (cables.begin(), cables.end(), [&] (const modular::Cable& x) { return x.from == from && x.to == to; });

            if ((bool) c.getProperty ("clear", false))
            {
                if (at == cables.end())
                    return fail ("no cable from " + juce::String (from) + " to " + juce::String (to));

                cables.erase (at);
            }
            else if (at != cables.end())
                at->level = (double) level / 100.0;
            else
                cables.push_back ({ from, to, (double) level / 100.0 });
        }

        synth->setCables (cables);
        juce::Array<juce::var> linkedIds;

        for (auto* mt : linkedModules (*ctx.edit, id))
        {
            if (auto* other = dynamic_cast<ModularPlugin*> (modulePlugin (*mt)))
                other->setCables (cables);

            linkedIds.add ("p" + mt->state.getProperty ("dawdModule").toString());
        }

        return resultObj (true, { { "plugin", id }, { "patch", synth->patchVar() }, { "linked", linkedIds } });
    }

    // Content of a clip for display: audio as peaks (max |level| per
    // bucket over the audible range), MIDI as notes and controllers
    // (seconds and beats relative to the clip start). Read-only — the UI draws waveform/notes from it.
    juce::var opClipPeaks (DawdContext& ctx, const juce::var& cmd)
    {
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto buckets = juce::jlimit (8, 2000, (int) (double) cmd.getProperty ("buckets", 200.0));
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* clip = findClipByName (*tracks[trackIndex], name);

        if (clip == nullptr)
            return resultObj (false, { { "error", "no such clip: " + name } });

        auto pos = clip->getPosition();

        if (auto* mc = dynamic_cast<te::MidiClip*> (clip))
        {
            juce::Array<juce::var> notes;
            auto clipStart = pos.getStart().inSeconds();

            for (auto* n : mc->getSequence().getNotes())
            {
                auto r = n->getEditTimeRange (*mc);
                auto s0 = r.getStart().inSeconds() - clipStart;

                // Only what sounds: do not report notes before the clip start or after the
                // end (hidden after trimClip/splitClip)
                if (s0 < -0.0005 || s0 >= pos.getLength().inSeconds() - 0.0005)
                    continue;
                auto b0 = secondsToBeats (*ctx.edit, clipStart, s0);
                auto note = resultObj (true, { { "pitch", n->getNoteNumber() },
                                               { "start", s0 },
                                               { "length", r.getLength().inSeconds() },
                                               { "beat", std::round (b0 * 1000.0) / 1000.0 },
                                               { "beats", std::round (secondsToBeats (*ctx.edit, clipStart + s0, r.getLength().inSeconds()) * 1000.0) / 1000.0 },
                                               { "velocity", n->getVelocity() } });

                // MPE expression of the note (bend/pressure/slide, beats from the note start)
                const auto expr = noteExpressionVar (*n);

                if (auto* ex = expr.getDynamicObject())
                    for (auto& prop : ex->getProperties())
                        note.getDynamicObject()->setProperty (prop.name, prop.value);

                notes.add (note);
            }

            auto res = resultObj (true, { { "type", "midi" }, { "notes", notes }, { "controllers", clipControllers (*ctx.edit, *mc) },
                                          { "content", clipContentId (*mc) } });

            if (mc->getMPEMode())
                res.getDynamicObject()->setProperty ("mpe", true);

            // Names of the controllers on the external device of the track
            if (auto* external = externalMidiOf (*ctx.edit, *tracks[trackIndex]))
                if (auto names = external->status().getProperty ("controllers", {}); names.isObject())
                    res.getDynamicObject()->setProperty ("controllerNames", names);

            return res;
        }

        auto* ac = dynamic_cast<te::AudioClipBase*> (clip);

        if (ac == nullptr)
            return resultObj (false, { { "error", "no audio in clip" } });

        // Warped: the original file (clipSourceTime computes in its seconds)
        std::unique_ptr<juce::AudioFormatReader> reader (
            te::AudioFileUtils::createReaderFor (*ctx.engine, unwarpedFile (*ac)));

        if (reader == nullptr && ! unwarpedFile (*ac).existsAsFile())
            return resultObj (false, { { "error", "audio file missing: " + unwarpedFile (*ac).getFullPathName() } });

        if (reader == nullptr)
            return resultObj (false, { { "error", "cannot read clip file" } });

        auto sr = reader->sampleRate;
        auto len = pos.getLength().inSeconds();
        juce::Array<juce::var> peaks;

        for (int b = 0; b < buckets; ++b)
        {
            // Bucket in clip time -> position in the file (tempo, loop,
            // warp markers: clipSourceTime); past the loop end the
            // bucket duration from the start
            auto t0 = len * b / buckets, t1 = len * (b + 1) / buckets;
            auto s0 = clipSourceTime (*ac, t0), s1 = clipSourceTime (*ac, t1);

            if (s1 <= s0)
                s1 = s0 + (t1 - t0);

            // Reversed: clipSourceTime counts in the reversed copy the
            // engine plays — the same range read from the end of the file
            if (ac->getIsReversed())
            {
                const auto fileLen = (double) reader->lengthInSamples / sr;
                const auto r0 = fileLen - s1;
                s1 = fileLen - s0;
                s0 = r0;
            }

            auto start = (juce::int64) (s0 * sr);
            auto per = juce::jmax ((juce::int64) 1, (juce::int64) ((s1 - s0) * sr));
            float lo = 0, hi = 0, mx = 0;

            if (start >= 0 && start < reader->lengthInSamples)
            {
                juce::Range<float> lev[2];
                auto ch = (int) juce::jmin (2u, reader->numChannels);
                reader->readMaxLevels (start, (int) juce::jmin (per, reader->lengthInSamples - start), lev, ch);

                for (int c = 0; c < ch; ++c)
                {
                    lo = juce::jmin (lo, lev[c].getStart());
                    hi = juce::jmax (hi, lev[c].getEnd());
                }

                mx = juce::jmax (-lo, hi);
            }

            peaks.add (std::round (mx * 1000.0f) / 1000.0f);
        }

        // File seconds at clip start and end (original file, also
        // warped): the flow UI uses them to put warp markers at the spot that
        // is playing there right now; file = that file (Chop in the audio
        // editor: addClip with a range of it)
        auto r3 = [] (double v) { return std::round (v * 1000.0) / 1000.0; };
        return resultObj (true, { { "type", "audio" }, { "peaks", peaks }, { "file", unwarpedFile (*ac).getFullPathName() },
                                  { "sourceStart", r3 (clipSourceTime (*ac, 0.0)) }, { "sourceEnd", r3 (clipSourceTime (*ac, len)) } });
    }

    // Spectrogram for display (3D view in the Flow UI): frames over the
    // audible range x bands on a log frequency axis, level in dBFS per cell
    // (sine of full scale = 0 dB). Three sources:
    // - {track, name}: an audio clip — reads its file like clipPeaks (tempo,
    //   loop, warp markers via clipSourceTime), before gain, fades and clip
    //   plugins;
    // - {track} without name: the whole track rendered like a stem
    //   (renderMixRange: lanes, MIDI through its instrument, its chain,
    //   without the master chain; section or start/end narrow it);
    // - {file, start?, end?}: an audio file (the reference song).
    // Read-only.
    juce::var opClipSpectrum (DawdContext& ctx, const juce::var& cmd)
    {
        auto frames = juce::jlimit (8, 256, (int) (double) cmd.getProperty ("frames", 96.0));
        auto bands = juce::jlimit (8, 256, (int) (double) cmd.getProperty ("bands", 96.0));
        auto r3 = [] (double v) { return std::round (v * 1000.0) / 1000.0; };
        juce::NamedValueSet head;   // source fields of the answer
        std::function<double (double)> sourceTime;   // view seconds -> file seconds
        double len = 0.0;

        // Rendered track: the temp file goes after the reader (declared first)
        juce::File tmp;
        const juce::ScopeGuard removeTmp { [&] { if (tmp != juce::File()) tmp.deleteFile(); } };
        std::unique_ptr<juce::AudioFormatReader> reader;

        if (cmd.hasProperty ("file"))
        {
            auto path = cmd.getProperty ("file", {}).toString();
            juce::File file (juce::File::isAbsolutePath (path) ? path : juce::String());

            if (path.isEmpty() || ! file.existsAsFile())
                return resultObj (false, { { "error", "no such file: " + path } });

            reader.reset (ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (file));

            if (reader == nullptr)
                return resultObj (false, { { "error", "cannot read audio file: " + file.getFileName() } });

            const auto fileLen = (double) reader->lengthInSamples / reader->sampleRate;
            const double start = cmd.getProperty ("start", 0.0);
            const double end = cmd.hasProperty ("end") ? (double) cmd.getProperty ("end", 0.0) : fileLen;

            if (start < 0.0 || end <= start || end > fileLen + 1e-3)
                return resultObj (false, { { "error", "need 0 <= start < end <= file length (" + juce::String (r3 (fileLen)) + " s)" } });

            len = end - start;
            sourceTime = [start] (double t) { return start + t; };
            head.set ("source", "file");
            head.set ("file", file.getFullPathName());
            head.set ("name", file.getFileName());
            head.set ("start", r3 (start));
            head.set ("end", r3 (end));
        }
        else if (! cmd.hasProperty ("name"))
        {
            if (! cmd.hasProperty ("track"))
                return resultObj (false, { { "error", "need {track, name} (a clip), {track} (the whole track) or {file} (a song)" } });

            tmp = uniqueTempFile ("dawd-spectrum", ".wav");
            double start = 0.0, end = 0.0;
            int trackIndex = -1;

            if (auto err = renderMixRange (ctx, cmd, tmp, start, end, trackIndex); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            reader.reset (ctx.engine->getAudioFileFormatManager().getWavFormat()->createReaderFor (new juce::FileInputStream (tmp), true));

            if (reader == nullptr)
                return resultObj (false, { { "error", "cannot read render" } });

            len = end - start;
            sourceTime = [] (double t) { return t; };
            head.set ("source", "track");
            head.set ("track", trackIndex);
            head.set ("name", userTracks (*ctx.edit)[trackIndex]->getName());
            head.set ("start", r3 (start));
            head.set ("end", r3 (end));
        }
        else
        {
            auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
            auto name = cmd.getProperty ("name", {}).toString();
            auto tracks = userTracks (*ctx.edit);

            if (trackIndex < 0 || trackIndex >= tracks.size())
                return resultObj (false, { { "error", "no such track" } });

            auto* clip = findClipByName (*tracks[trackIndex], name);

            if (clip == nullptr)
                return resultObj (false, { { "error", "no such clip: " + name } });

            auto* ac = dynamic_cast<te::AudioClipBase*> (clip);

            if (ac == nullptr)
                return resultObj (false, { { "error", "no audio in clip: clipSpectrum reads audio clips (leave out name for the whole track through its instrument)" } });

            reader.reset (te::AudioFileUtils::createReaderFor (*ctx.engine, unwarpedFile (*ac)));

            if (reader == nullptr && ! unwarpedFile (*ac).existsAsFile())
                return resultObj (false, { { "error", "audio file missing: " + unwarpedFile (*ac).getFullPathName() } });

            if (reader == nullptr)
                return resultObj (false, { { "error", "cannot read clip file" } });

            len = ac->getPosition().getLength().inSeconds();
            sourceTime = [ac] (double t) { return clipSourceTime (*ac, t); };
            head.set ("source", "clip");
            head.set ("track", trackIndex);
            head.set ("name", clip->getName());
        }

        const auto sr = reader->sampleRate;
        const double minHz = 30.0, maxHz = juce::jmin (16000.0, 0.45 * sr);
        constexpr int fftOrder = 12, fftSize = 1 << fftOrder;
        juce::dsp::FFT fft (fftOrder);
        juce::dsp::WindowingFunction<float> window (fftSize, juce::dsp::WindowingFunction<float>::hann, false);
        std::vector<float> fftData (2 * fftSize);
        const int chans = (int) juce::jmin (2u, reader->numChannels);
        juce::AudioBuffer<float> buf (juce::jmax (1, chans), fftSize);
        // Hann window: a sine of amplitude 1 peaks at fftSize / 4
        const double ref = fftSize / 4.0;
        const double binHz = sr / fftSize;
        juce::Array<juce::var> rows;
        double peak = -120.0;

        for (int f = 0; f < frames; ++f)
        {
            // Window centred on the frame (view time -> file seconds)
            auto s = sourceTime (len * (f + 0.5) / frames);
            auto start = (juce::int64) (s * sr) - fftSize / 2;
            buf.clear();

            if (start + fftSize > 0 && start < reader->lengthInSamples)
            {
                auto from = juce::jmax ((juce::int64) 0, start);
                auto n = (int) juce::jmin ((juce::int64) fftSize - (from - start), reader->lengthInSamples - from);
                reader->read (&buf, (int) (from - start), n, from, true, chans > 1);
            }

            std::fill (fftData.begin(), fftData.end(), 0.0f);

            for (int i = 0; i < fftSize; ++i)
                fftData[(size_t) i] = chans > 1 ? 0.5f * (buf.getSample (0, i) + buf.getSample (1, i)) : buf.getSample (0, i);

            window.multiplyWithWindowingTable (fftData.data(), (size_t) fftSize);
            fft.performFrequencyOnlyForwardTransform (fftData.data());
            juce::Array<juce::var> row;

            for (int b = 0; b < bands; ++b)
            {
                // Band edges on the log axis; the loudest FFT bin inside. Low
                // bands are narrower than a bin: there the level between the
                // two bins around the band centre (linear)
                auto f0 = minHz * std::pow (maxHz / minHz, (double) b / bands);
                auto f1 = minHz * std::pow (maxHz / minHz, (double) (b + 1) / bands);
                auto k0 = (int) std::ceil (f0 / binHz), k1 = (int) std::floor (f1 / binHz);
                float m = 0.0f;

                if (k1 < k0)
                {
                    auto x = std::sqrt (f0 * f1) / binHz;
                    auto k = (int) x;
                    auto t = (float) (x - k);
                    m = fftData[(size_t) k] * (1.0f - t) + fftData[(size_t) k + 1] * t;
                }

                for (int k = juce::jmax (1, k0); k <= juce::jmin (fftSize / 2, k1); ++k)
                    m = juce::jmax (m, fftData[(size_t) k]);

                auto db = juce::jlimit (-120.0, 0.0, 20.0 * std::log10 (juce::jmax (1.0e-7, m / ref)));
                peak = juce::jmax (peak, db);
                row.add ((int) std::round (db));
            }

            rows.add (row);
        }

        auto res = resultObj (true, { { "length", r3 (len) },
                                      { "frames", frames }, { "bands", bands }, { "minHz", minHz }, { "maxHz", std::round (maxHz) },
                                      { "peakDb", (int) std::round (peak) }, { "db", rows } });

        for (auto& kv : head)
            res.getDynamicObject()->setProperty (kv.name, kv.value);

        return res;
    }

    // Spectrogram of an audio clip for display: time x frequency over the
    // audible range, like clipPeaks (same source times: tempo, loop, warp).
    // Per column a Hann-windowed FFT (2048) of the channel sum centred on the
    // column; rows log-spaced from fMin to fMax, level in dBFS (a full-scale
    // sine reads 0) per row as the strongest FFT bin in it, floored at -100.
    // Read-only — the Flow UI paints it in the clip instead of the waveform.
    juce::var opClipSpectrogram (DawdContext& ctx, const juce::var& cmd)
    {
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* clip = findClipByName (*tracks[trackIndex], name);

        if (clip == nullptr)
            return resultObj (false, { { "error", "no such clip: " + name } });

        auto* ac = dynamic_cast<te::AudioClipBase*> (clip);

        if (ac == nullptr)
            return resultObj (false, { { "error", "not an audio clip: " + name + " (a MIDI clip has no spectrogram - freeze the track or bounce the node first)" } });

        const auto file = unwarpedFile (*ac);
        std::unique_ptr<juce::AudioFormatReader> reader (te::AudioFileUtils::createReaderFor (*ctx.engine, file));

        if (reader == nullptr)
            return resultObj (false, { { "error", file.existsAsFile() ? juce::String ("cannot read clip file")
                                                                      : "audio file missing: " + file.getFullPathName() } });

        const double sr = reader->sampleRate;
        const int columns = juce::jlimit (8, 2000, (int) (double) cmd.getProperty ("columns", 200.0));
        const int bins = juce::jlimit (16, 256, (int) (double) cmd.getProperty ("bins", 64.0));
        const double nyq = sr * 0.5;
        const double fMax = juce::jlimit (100.0, nyq, (double) cmd.getProperty ("fMax", juce::jmin (16000.0, nyq)));
        const double fMin = juce::jlimit (10.0, fMax * 0.5, (double) cmd.getProperty ("fMin", 30.0));
        constexpr int order = 11, size = 1 << order;
        constexpr double floorDb = -100.0;

        juce::dsp::FFT fft (order);
        juce::dsp::WindowingFunction<float> window ((size_t) size, juce::dsp::WindowingFunction<float>::hann, false);
        std::vector<float> data (2 * size);
        const auto ch = (int) juce::jmax (1u, juce::jmin (2u, reader->numChannels));
        juce::AudioBuffer<float> buf (ch, size);

        // Rows: band edges log-spaced; FFT bins per row (at least the bin of
        // the centre, so low rows narrower than a bin still show something)
        const double binHz = sr / size;
        std::vector<std::pair<int, int>> rows ((size_t) bins);
        juce::Array<juce::var> freqs;

        for (int r = 0; r < bins; ++r)
        {
            auto edge = [&] (double k) { return fMin * std::pow (fMax / fMin, k / bins); };
            const double lo = edge (r), hi = edge (r + 1), centre = std::sqrt (lo * hi);
            int b0 = (int) std::ceil (lo / binHz), b1 = (int) std::floor (hi / binHz);

            if (b1 < b0)
                b0 = b1 = (int) std::round (centre / binHz);

            rows[(size_t) r] = { juce::jlimit (1, size / 2, b0), juce::jlimit (1, size / 2, b1) };
            freqs.add (std::round (centre));
        }

        // Hann: a full-scale sine has the magnitude size/4 at its bin
        const double ref = size / 4.0;
        const auto len = clip->getPosition().getLength().inSeconds();
        juce::Array<juce::var> db;

        for (int c = 0; c < columns; ++c)
        {
            const double tc = len * (c + 0.5) / columns;
            const auto played = (juce::int64) std::llround (clipSourceTime (*ac, tc) * sr);
            const auto centre = ac->getIsReversed() ? reader->lengthInSamples - played : played;   // like clipPeaks
            const auto start = centre - size / 2;
            juce::Array<juce::var> col;

            buf.clear();

            if (centre >= 0 && start < reader->lengthInSamples)
            {
                const auto from = juce::jmax ((juce::int64) 0, start);
                const auto n = (int) juce::jmin ((juce::int64) size - (from - start), reader->lengthInSamples - from);
                reader->read (&buf, (int) (from - start), n, from, true, ch > 1);
            }

            std::fill (data.begin(), data.end(), 0.0f);

            for (int k = 0; k < ch; ++k)
                juce::FloatVectorOperations::addWithMultiply (data.data(), buf.getReadPointer (k), 1.0f / (float) ch, size);

            window.multiplyWithWindowingTable (data.data(), (size_t) size);
            fft.performFrequencyOnlyForwardTransform (data.data());

            for (auto [b0, b1] : rows)
            {
                float m = 0.0f;

                for (int b = b0; b <= b1; ++b)
                    m = juce::jmax (m, data[(size_t) b]);

                const double v = m > 0.0f ? 20.0 * std::log10 (m / ref) : floorDb;
                col.add ((int) std::round (juce::jlimit (floorDb, 0.0, v)));
            }

            db.add (col);
        }

        return resultObj (true, { { "type", "audio" }, { "columns", columns }, { "bins", bins },
                                  { "fMin", std::round (fMin) }, { "fMax", std::round (fMax) }, { "scale", "log" },
                                  { "floorDb", floorDb }, { "frequencies", freqs }, { "db", db } });
    }

    namespace
    {
        // Assignment of a sampler as a list (listSamples, answer of setSamples)
        juce::var samplesOf (te::SamplerPlugin& sp)
        {
            juce::Array<juce::var> out;

            for (int i = 0; i < sp.getNumSounds(); ++i)
            {
                auto o = new juce::DynamicObject();
                o->setProperty ("index", i);
                o->setProperty ("name", sp.getSoundName (i));
                o->setProperty ("file", sp.getSoundMedia (i));

                if (! te::SourceFileReference::findFileFromString (sp.edit, sp.getSoundMedia (i)).existsAsFile())
                    o->setProperty ("missing", true);   // file missing: the key stays silent
                o->setProperty ("root", sp.getKeyNote (i));
                o->setProperty ("low", sp.getMinKey (i));
                o->setProperty ("high", sp.getMaxKey (i));
                o->setProperty ("gainDb", (double) sp.getSoundGainDb (i));
                o->setProperty ("pan", (double) sp.getSoundPan (i));
                o->setProperty ("oneShot", sp.isSoundOpenEnded (i));
                o->setProperty ("start", sp.getSoundStartTime (i));
                o->setProperty ("length", sp.getSoundLength (i));

                // Velocity layers only if set (old assignments stay short)
                if (sp.getSoundMinVelocity (i) != 1 || sp.getSoundMaxVelocity (i) != 127)
                {
                    o->setProperty ("velLow", sp.getSoundMinVelocity (i));
                    o->setProperty ("velHigh", sp.getSoundMaxVelocity (i));
                }

                if (sp.getSoundRoundRobinGroup (i) > 0)
                    o->setProperty ("roundRobin", sp.getSoundRoundRobinGroup (i));

                if (sp.getSoundChokeGroup (i) > 0)
                    o->setProperty ("choke", sp.getSoundChokeGroup (i));

                if (sp.getSoundAttack (i) > 0.0)
                    o->setProperty ("attack", sp.getSoundAttack (i));

                if (sp.getSoundRelease (i) > 0.0)
                    o->setProperty ("release", sp.getSoundRelease (i));

                if (sp.isSoundMuted (i))
                    o->setProperty ("mute", true);

                out.add (juce::var (o));
            }

            return out;
        }

        // Release only acts from the note-off — one-shots play to the end
        void warnReleaseOnOneShot (te::SamplerPlugin& sp, int idx, juce::Array<juce::var>& warnings)
        {
            if (sp.getSoundRelease (idx) > 0.0 && sp.isSoundOpenEnded (idx))
                warnings.add (sp.getSoundName (idx) + ": release has no effect on a one-shot (it plays to its end) - set oneShot false");
        }

        te::SamplerPlugin* samplerFor (DawdContext& ctx, const juce::var& cmd, juce::String& id, juce::String& err)
        {
            auto* plugin = pluginFor (ctx, cmd, id);

            if (plugin == nullptr)
            {
                err = "no such plugin: " + id;
                return nullptr;
            }

            auto* sp = dynamic_cast<te::SamplerPlugin*> (plugin);

            if (sp == nullptr)
                err = "not a sampler: " + plugin->getName() + " (use a Sampler or Drum Kit module)";

            return sp;
        }
    }

    // A file for a sampler key or the grains of Scree: decoded to a playable
    // format and copied into the project when it lies outside (library,
    // mounted disk) — the project stays complete even if the source
    // disappears; the bundled kits stay where they are. Empty file + err on
    // failure.
    juce::File sampleFileFor (DawdContext& ctx, const juce::String& path, juce::String& err)
    {
        if (path.isEmpty() || ! juce::File (path).existsAsFile())
        {
            err = "no such file: " + path;
            return {};
        }

        auto file = playableAudioFile (ctx, juce::File (path), err);

        if (err.isNotEmpty())
            return {};

        if (! te::AudioFile (*ctx.engine, file).isValid())
        {
            err = "cannot read audio file: " + juce::File (path).getFileName();
            return {};
        }

        if (ctx.tree && ! file.isAChildOf (ctx.tree->projectDir) && ! file.isAChildOf (kitsDirectory()))
        {
            auto dir = ctx.tree->projectDir.getChildFile ("media").getChildFile ("samples");
            auto dest = dir.getChildFile (file.getFileName());

            for (int n = 2; dest.existsAsFile() && dest.getSize() != file.getSize(); ++n)
                dest = dir.getChildFile (file.getFileNameWithoutExtension() + " (" + juce::String (n) + ")"
                                         + file.getFileExtension());

            if (! dest.existsAsFile() && ! (dir.createDirectory().wasOk() && file.copyFileTo (dest)))
            {
                err = "cannot copy into the project: " + dest.getFullPathName();
                return {};
            }

            recordOrigins (dest, { file.getFullPathName() });   // licence block: source of the copy
            file = dest;
        }

        return file;
    }

    // Put samples on keys of a sampler module: note = one key
    // (drums, one-shot), otherwise low/high/root (melodic, transposed from
    // root). start/length cut out a section (e.g. a slice from
    // a song). Replaces the assignment, append appends. Check everything
    // first, then set — an error leaves the sampler unchanged.
    juce::var opSetSamples (DawdContext& ctx, const juce::var& cmd)
    {
        juce::String id, err;
        auto* sp = samplerFor (ctx, cmd, id, err);

        if (sp == nullptr)
            return resultObj (false, { { "error", err } });

        // Change single samples without sending the list again (field test
        // 1b: for the gain of one sample everything had to be sent again)
        if (cmd.hasProperty ("update"))
        {
            if (cmd.hasProperty ("samples"))
                return resultObj (false, { { "error", "use samples (replace/append) or update, not both" } });

            auto* ups = cmd.getProperty ("update", {}).getArray();

            if (ups == nullptr || ups->isEmpty())
                return resultObj (false, { { "error", "update must be a list of {index | name, file?, gainDb?, pan?, mute?, note? | root?/low?/high?, velLow?/velHigh?, roundRobin?, choke?, attack?, release?, oneShot?, start?, length?, rename?}" } });

            static const juce::StringArray upKnown { "index", "name", "file", "gainDb", "pan", "mute", "note", "root", "low", "high", "velLow", "velHigh", "roundRobin",
                                                     "choke", "attack", "release", "oneShot", "start", "length", "rename" };
            sp->flushPendingUpdates();

            struct Up { int idx; juce::var v; juce::File file; };
            std::vector<Up> todo;

            // Check everything first, then change — no half update
            for (int i = 0; i < ups->size(); ++i)
            {
                auto& u = ups->getReference (i);
                auto where = "update " + juce::String (i) + ": ";

                if (auto* so = u.getDynamicObject())
                    for (auto& prop : so->getProperties())
                        if (! upKnown.contains (prop.name.toString()))
                            return resultObj (false, { { "error", where + "unknown field " + prop.name.toString()
                                                                    + " (use: " + upKnown.joinIntoString (", ") + ")" } });
                int idx = -1;

                if (u.hasProperty ("index"))
                    idx = (int) u.getProperty ("index", -1);
                else
                    for (int k = 0; k < sp->getNumSounds(); ++k)
                        if (sp->getSoundName (k) == u.getProperty ("name", {}).toString())
                            { idx = k; break; }

                if (idx < 0 || idx >= sp->getNumSounds())
                    return resultObj (false, { { "error", where + "no such sample (give index from listSamples or its name)" } });

                auto num = [&] (const char* key, double lo, double hi) -> juce::String
                {
                    if (u.hasProperty (key) && ((double) u.getProperty (key, 0.0) < lo || (double) u.getProperty (key, 0.0) > hi))
                        return where + juce::String (key) + " must be " + juce::String (lo) + ".." + juce::String (hi);
                    return {};
                };

                for (auto e : { num ("gainDb", -96, 48), num ("pan", -1, 1), num ("note", 0, 127), num ("root", 0, 127),
                                num ("low", 0, 127), num ("high", 0, 127), num ("velLow", 1, 127), num ("velHigh", 1, 127),
                                num ("roundRobin", 0, 127), num ("choke", 0, 127), num ("attack", 0, 10),
                                num ("release", 0, 10), num ("start", 0, 1.0e6), num ("length", 0, 1.0e6) })
                    if (e.isNotEmpty())
                        return resultObj (false, { { "error", e } });

                if ((int) u.getProperty ("velLow", sp->getSoundMinVelocity (idx)) > (int) u.getProperty ("velHigh", sp->getSoundMaxVelocity (idx)))
                    return resultObj (false, { { "error", where + "velLow must not be above velHigh" } });

                if (u.hasProperty ("mute") && ! u.getProperty ("mute", {}).isBool())
                    return resultObj (false, { { "error", where + "mute must be true or false" } });

                // Another file on the same key: the settings stay (field
                // tests 2/3: a different kick meant sending the whole kit)
                juce::File file;

                if (u.hasProperty ("file"))
                {
                    juce::String fileErr;
                    file = sampleFileFor (ctx, u.getProperty ("file", {}).toString(), fileErr);

                    if (fileErr.isNotEmpty())
                        return resultObj (false, { { "error", where + fileErr } });
                }

                todo.push_back ({ idx, u, file });
            }

            for (auto& [idx, u, file] : todo)
            {
                int root = sp->getKeyNote (idx), low = sp->getMinKey (idx), high = sp->getMaxKey (idx);

                if (u.hasProperty ("note"))
                {
                    root = low = high = (int) u.getProperty ("note", root);
                    sp->setSoundOpenEnded (idx, true);
                }

                root = (int) u.getProperty ("root", root);
                low = (int) u.getProperty ("low", low);
                high = (int) u.getProperty ("high", high);

                if (low > high)
                    return resultObj (false, { { "error", "low must not be above high" } });

                sp->setSoundParams (idx, root, low, high);
                sp->setSoundGains (idx, (float) (double) u.getProperty ("gainDb", (double) sp->getSoundGainDb (idx)),
                                   (float) (double) u.getProperty ("pan", (double) sp->getSoundPan (idx)));

                if (u.hasProperty ("oneShot"))
                    sp->setSoundOpenEnded (idx, (bool) u.getProperty ("oneShot", false));

                if (u.hasProperty ("velLow") || u.hasProperty ("velHigh"))
                    sp->setSoundVelocityRange (idx, (int) u.getProperty ("velLow", sp->getSoundMinVelocity (idx)),
                                               (int) u.getProperty ("velHigh", sp->getSoundMaxVelocity (idx)));

                if (u.hasProperty ("roundRobin") || u.hasProperty ("choke"))
                    sp->setSoundGroups (idx, (int) u.getProperty ("roundRobin", sp->getSoundRoundRobinGroup (idx)),
                                        (int) u.getProperty ("choke", sp->getSoundChokeGroup (idx)));

                if (u.hasProperty ("attack") || u.hasProperty ("release"))
                    sp->setSoundEnvelope (idx, (double) u.getProperty ("attack", sp->getSoundAttack (idx)),
                                          (double) u.getProperty ("release", sp->getSoundRelease (idx)));

                if (file != juce::File())
                {
                    // The name follows the file like a new sample (rename
                    // below wins). The excerpt of the old file does not fit
                    // the new one: whole file unless start/length are given
                    sp->setSoundName (idx, juce::File (u.getProperty ("file", {}).toString()).getFileNameWithoutExtension());
                    sp->setSoundMedia (idx, file.getFullPathName());
                    sp->setSoundExcerpt (idx, 0.0, 0.0);
                }

                if (u.hasProperty ("start") || u.hasProperty ("length"))
                    sp->setSoundExcerpt (idx, (double) u.getProperty ("start", sp->getSoundStartTime (idx)),
                                         (double) u.getProperty ("length", sp->getSoundLength (idx)));

                if (u.hasProperty ("mute"))
                    sp->setSoundMuted (idx, (bool) u.getProperty ("mute", false));

                if (u.hasProperty ("rename"))
                    sp->setSoundName (idx, u.getProperty ("rename", {}).toString());
            }

            sp->flushPendingUpdates();
            juce::Array<juce::var> warnings;

            for (auto& t : todo)
                warnReleaseOnOneShot (*sp, t.idx, warnings);

            auto params = new juce::DynamicObject();
            params->setProperty ("plugin", id);
            params->setProperty ("param", id);
            params->setProperty ("samples", sp->getNumSounds());
            params->setProperty ("updated", (int) todo.size());
            recordNodeAction (ctx, "process", "setSamples", juce::var (params), {}, true);
            auto r = resultObj (true, { { "plugin", id }, { "samples", samplesOf (*sp) } });

            if (! warnings.isEmpty())
                r.getDynamicObject()->setProperty ("warnings", warnings);

            return r;
        }

        auto* list = cmd.getProperty ("samples", {}).getArray();

        if (list == nullptr)
            return resultObj (false, { { "error", "samples must be a list of {file, note | low/high/root, ...}" } });

        const bool append = (bool) cmd.getProperty ("append", false);

        if ((append ? sp->getNumSounds() : 0) + list->size() > 64)
            return resultObj (false, { { "error", "too many samples (a sampler holds at most 64)" } });

        struct Spec
        {
            juce::File file;
            juce::String name;
            int root = 60, low = 0, high = 127, velLow = 1, velHigh = 127, roundRobin = 0, choke = 0;
            float gainDb = 0.0f, pan = 0.0f;
            bool oneShot = false, mute = false;
            double start = 0.0, length = 0.0, attack = 0.0, release = 0.0;
        };

        std::vector<Spec> specs;

        for (int i = 0; i < list->size(); ++i)
        {
            auto& s = list->getReference (i);
            auto where = "sample " + juce::String (i) + ": ";

            // Do not silently swallow unknown fields (keyNote/minNote/maxNote
            // from the engine are called root/low/high here)
            static const juce::StringArray known { "file", "note", "root", "low", "high", "velLow", "velHigh", "roundRobin", "choke", "name", "gainDb", "pan",
                                                   "mute", "oneShot", "start", "length", "attack", "release" };

            if (auto* so = s.getDynamicObject())
                for (auto& prop : so->getProperties())
                    if (! known.contains (prop.name.toString()))
                        return resultObj (false, { { "error", where + "unknown field " + prop.name.toString()
                                                                + " (use: " + known.joinIntoString (", ") + ")" } });
            auto path = s.getProperty ("file", {}).toString();
            Spec spec;
            juce::String fileErr;
            spec.file = sampleFileFor (ctx, path, fileErr);

            if (fileErr.isNotEmpty())
                return resultObj (false, { { "error", where + fileErr } });

            auto inRange = [] (const juce::var& v) { return (double) v >= 0.0 && (double) v <= 127.0; };

            if (s.hasProperty ("note"))
            {
                if (! inRange (s.getProperty ("note", -1)))
                    return resultObj (false, { { "error", where + "note must be 0..127" } });

                spec.root = spec.low = spec.high = (int) s.getProperty ("note", 60);
                spec.oneShot = true;

                // root in addition: the key stays, the sample sounds detuned
                // (like update; field test 1e: the full list discarded root,
                // the tuned-up kick fell back when the hat was swapped)
                if (s.hasProperty ("root"))
                {
                    if (! inRange (s.getProperty ("root", -1)))
                        return resultObj (false, { { "error", where + "root must be 0..127" } });

                    spec.root = (int) s.getProperty ("root", spec.root);
                }
            }
            else
            {
                spec.root = (int) s.getProperty ("root", 60);
                spec.low = (int) s.getProperty ("low", juce::jmax (0, spec.root - 24));
                spec.high = (int) s.getProperty ("high", juce::jmin (127, spec.root + 24));

                for (auto key : { "root", "low", "high" })
                    if (s.hasProperty (key) && ! inRange (s.getProperty (key, -1)))
                        return resultObj (false, { { "error", where + juce::String (key) + " must be 0..127" } });

                if (spec.low > spec.high)
                    return resultObj (false, { { "error", where + "low must not be above high" } });
            }

            // Velocity layer: the sample only sounds for hits velLow..velHigh
            for (auto key : { "velLow", "velHigh" })
                if (s.hasProperty (key) && ((double) s.getProperty (key, 0) < 1.0 || (double) s.getProperty (key, 0) > 127.0))
                    return resultObj (false, { { "error", where + juce::String (key) + " must be 1..127" } });

            spec.velLow = (int) s.getProperty ("velLow", 1);
            spec.velHigh = (int) s.getProperty ("velHigh", 127);

            if (spec.velLow > spec.velHigh)
                return resultObj (false, { { "error", where + "velLow must not be above velHigh" } });

            // Round robin: samples of the same group on one key take
            // turns; choke: a sample stops the sounding ones of its group
            for (auto key : { "roundRobin", "choke" })
                if (s.hasProperty (key) && ((double) s.getProperty (key, 0) < 0.0 || (double) s.getProperty (key, 0) > 127.0))
                    return resultObj (false, { { "error", where + juce::String (key) + " must be 0..127 (0 = none)" } });

            spec.roundRobin = (int) s.getProperty ("roundRobin", 0);
            spec.choke = (int) s.getProperty ("choke", 0);

            // Envelope: attack from note start, release from note-off (seconds)
            for (auto key : { "attack", "release" })
                if (s.hasProperty (key) && ((double) s.getProperty (key, 0) < 0.0 || (double) s.getProperty (key, 0) > 10.0))
                    return resultObj (false, { { "error", where + juce::String (key) + " must be 0..10 seconds" } });

            spec.attack = (double) s.getProperty ("attack", 0.0);
            spec.release = (double) s.getProperty ("release", 0.0);

            if (s.hasProperty ("mute") && ! s.getProperty ("mute", {}).isBool())
                return resultObj (false, { { "error", where + "mute must be true or false" } });

            spec.mute = (bool) s.getProperty ("mute", false);
            spec.oneShot = (bool) s.getProperty ("oneShot", spec.oneShot);
            spec.gainDb = (float) (double) s.getProperty ("gainDb", 0.0);
            spec.pan = (float) (double) s.getProperty ("pan", 0.0);
            spec.start = (double) s.getProperty ("start", 0.0);
            spec.length = (double) s.getProperty ("length", 0.0);
            spec.name = s.getProperty ("name", juce::File (path).getFileNameWithoutExtension()).toString();

            if (spec.gainDb < -96.0f || spec.gainDb > 48.0f || spec.pan < -1.0f || spec.pan > 1.0f)
                return resultObj (false, { { "error", where + "gainDb must be -96..48, pan -1..1" } });

            if (spec.start < 0.0 || spec.length < 0.0)
                return resultObj (false, { { "error", where + "start and length must not be negative" } });

            specs.push_back (spec);
        }

        if (! append)
            while (sp->getNumSounds() > 0)
                sp->removeSound (sp->getNumSounds() - 1);

        for (auto& spec : specs)
        {
            if (auto e = sp->addSound (spec.file.getFullPathName(), spec.name, spec.start, spec.length, spec.gainDb); e.isNotEmpty())
                return resultObj (false, { { "error", e } });

            auto idx = sp->getNumSounds() - 1;
            sp->setSoundParams (idx, spec.root, spec.low, spec.high);
            sp->setSoundGains (idx, spec.gainDb, spec.pan);
            sp->setSoundOpenEnded (idx, spec.oneShot);
            sp->setSoundVelocityRange (idx, spec.velLow, spec.velHigh);
            sp->setSoundGroups (idx, spec.roundRobin, spec.choke);
            sp->setSoundEnvelope (idx, spec.attack, spec.release);
            sp->setSoundMuted (idx, spec.mute);
        }

        sp->flushPendingUpdates();

        // Far detuned samples sound dull or quacky (field test 1b:
        // a Rhodes note played down by one and a half octaves)
        juce::Array<juce::var> warnings;

        for (auto& spec : specs)
            if (! (spec.low == spec.high) && juce::jmax (spec.root - spec.low, spec.high - spec.root) > 12)
                warnings.add (spec.name + ": plays up to " + juce::String (juce::jmax (spec.root - spec.low, spec.high - spec.root))
                              + " semitones away from its root " + juce::String (spec.root)
                              + " - it will sound dull or thin there; narrow low/high or add samples for other ranges (multisample)");

        for (int i = sp->getNumSounds() - (int) specs.size(); i < sp->getNumSounds(); ++i)
            warnReleaseOnOneShot (*sp, i, warnings);

        // Process action; repeated setSamples on the same module stays one
        auto params = new juce::DynamicObject();
        params->setProperty ("plugin", id);
        params->setProperty ("param", id);
        params->setProperty ("samples", sp->getNumSounds());
        params->setProperty ("append", append);
        recordNodeAction (ctx, "process", "setSamples", juce::var (params), {}, true);

        auto r = resultObj (true, { { "plugin", id }, { "samples", samplesOf (*sp) } });

        if (! warnings.isEmpty())
            r.getDynamicObject()->setProperty ("warnings", warnings);

        return r;
    }

    // Cut a recording into slices and lay them on the keys of a sampler, one
    // key after the other from note on: by onsets (one slice per hit), pitch
    // (one per note of a single voice) or beats (a slice every beats beats).
    // Source: a sample of this sampler, a file or an audio clip of the song.
    // The slices are excerpts of the one file (start/length), no new audio;
    // they replace the assignment. One error = nothing changed.
    juce::var opSliceSample (DawdContext& ctx, const juce::var& cmd)
    {
        auto fail = [] (const juce::String& e) { return resultObj (false, { { "error", e } }); };
        juce::String id, err;
        auto* sp = samplerFor (ctx, cmd, id, err);

        if (sp == nullptr)
            return fail (err);

        if (auto* o = cmd.getDynamicObject())
            for (auto [key, only] : { std::pair<const char*, const char*> { "sensitivity", "onsets" }, { "beats", "beats" }, { "bpm", "beats" }, { "firstBeat", "beats" } })
                if (o->hasProperty (key) && cmd.getProperty ("by", "onsets").toString() != only)
                    return fail (juce::String (key) + " only works with by: " + only);

        const auto by = cmd.getProperty ("by", "onsets").toString();

        if (by != "onsets" && by != "pitch" && by != "beats")
            return fail ("by must be onsets, pitch or beats");

        for (auto [key, lo, hi] : { std::tuple<const char*, double, double> { "sensitivity", 0.0, 1.0 }, { "beats", 0.125, 64.0 },
                                    { "bpm", 20.0, 400.0 }, { "note", 0.0, 127.0 } })
            if (cmd.hasProperty (key) && ! ((double) cmd.getProperty (key, 0.0) >= lo && (double) cmd.getProperty (key, 0.0) <= hi))
                return fail (juce::String (key) + " must be " + juce::String (lo) + ".." + juce::String (hi));

        if (cmd.hasProperty ("firstBeat") && ! cmd.hasProperty ("bpm"))
            return fail ("firstBeat needs bpm");

        // ── Source: file, its range in seconds, name, gain and pan ──
        juce::File file;
        juce::String base;
        double from = 0.0, to = 0.0;     // seconds of the file
        float gainDb = 0.0f, pan = 0.0f;
        te::AudioClipBase* ac = nullptr;
        const bool byClip = cmd.hasProperty ("track") || cmd.hasProperty ("name");

        if ((int) byClip + (int) cmd.hasProperty ("file") + (int) cmd.hasProperty ("sample") > 1)
            return fail ("give one source: sample (index or name in this sampler), file, or track and name of an audio clip");

        sp->flushPendingUpdates();

        if (byClip)
        {
            auto tracks = userTracks (*ctx.edit);
            const auto track = (int) (double) cmd.getProperty ("track", -1.0);
            const auto name = cmd.getProperty ("name", {}).toString();

            if (track < 0 || track >= tracks.size())
                return fail ("no such track");

            auto* clip = findClipByName (*tracks[track], name);

            for (int i = 0; clip == nullptr && i < tracks.size(); ++i)   // on a lane of the track
                if (laneGroupOf (*tracks[i]) == tracks[track])
                    clip = findClipByName (*tracks[i], name);

            if (clip == nullptr)
                return fail ("no such clip: " + name);

            ac = dynamic_cast<te::AudioClipBase*> (clip);

            if (ac == nullptr)
                return fail ("not an audio clip: " + name + " - bounce the MIDI track first (freezeTrack or bounceNode)");

            if (ac->isLooping())
                return fail ("\"" + name + "\" loops - stop the loop first (loopClip clear) or slice its file");

            if (ac->getIsReversed())
                return fail ("\"" + name + "\" plays backwards - turn reverse off first (setClip reverse: false)");

            file = unwarpedFile (*ac);
            from = juce::jmax (0.0, clipSourceTime (*ac, 0.0));
            to = clipSourceTime (*ac, ac->getPosition().getLength().inSeconds());
            base = name;
            gainDb = ac->getGainDB();
        }
        else if (cmd.hasProperty ("file"))
        {
            file = juce::File::isAbsolutePath (cmd.getProperty ("file", {}).toString()) ? juce::File (cmd.getProperty ("file", {}).toString()) : juce::File();

            if (! file.existsAsFile())
                return fail ("no such file: " + cmd.getProperty ("file", {}).toString());

            base = file.getFileNameWithoutExtension();
        }
        else
        {
            int idx = -1;

            if (! cmd.hasProperty ("sample"))
            {
                if (sp->getNumSounds() == 0)
                    return fail ("the sampler is empty - give file, or track and name of an audio clip");

                if (sp->getNumSounds() > 1)
                    return fail ("the sampler has " + juce::String (sp->getNumSounds()) + " samples - say which one (sample: index or name)");

                idx = 0;
            }
            else if (auto s = cmd.getProperty ("sample", {}); s.isString())
            {
                for (int k = 0; k < sp->getNumSounds() && idx < 0; ++k)
                    if (sp->getSoundName (k) == s.toString())
                        idx = k;
            }
            else
                idx = (int) s;

            if (idx < 0 || idx >= sp->getNumSounds())
                return fail ("no such sample (give index from listSamples or its name)");

            file = te::SourceFileReference::findFileFromString (*ctx.edit, sp->getSoundMedia (idx));
            base = sp->getSoundName (idx);
            gainDb = sp->getSoundGainDb (idx);
            pan = sp->getSoundPan (idx);
            from = sp->getSoundStartTime (idx);
            to = sp->getSoundLength (idx) > 0.0 ? from + sp->getSoundLength (idx) : 0.0;
        }

        if (! file.existsAsFile())
            return fail ("audio file missing: " + file.getFullPathName());

        // The grid of the song or a given tempo needs no analysis: that also
        // works on material whose licence forbids it
        const bool measured = by != "beats" || (ac == nullptr && ! cmd.hasProperty ("bpm"));

        if (measured)
            if (auto e = blockedFileError (ctx, file); e.isNotEmpty())
                return fail (e + " - by: beats with bpm cuts without an analysis");

        const auto playable = playableAudioFile (ctx, file, err);

        if (err.isNotEmpty())
            return fail (err);

        std::unique_ptr<juce::AudioFormatReader> reader (te::AudioFileUtils::createReaderFor (*ctx.engine, playable));

        if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
            return fail ("cannot read audio file: " + file.getFileName());

        const double rate = reader->sampleRate, fileLength = (double) reader->lengthInSamples / rate;
        to = to > 0.0 ? juce::jmin (to, fileLength) : fileLength;

        // start/end: seconds from the start of the source
        const double sourceStart = from, sourceLength = to - from;
        const double start = (double) cmd.getProperty ("start", 0.0), end = (double) cmd.getProperty ("end", sourceLength);

        if (! (start >= 0.0 && end > start && end <= sourceLength + 1.0e-3))
            return fail ("need 0 <= start < end <= length of the source (" + juce::String (sourceLength, 3) + " s)");

        from = sourceStart + start;
        to = juce::jmin (sourceStart + end, fileLength);

        if (to - from > (by == "pitch" ? 120.0 : 900.0))
            return fail (juce::String ("too long to slice at once (at most ") + (by == "pitch" ? "2 minutes by pitch" : "15 minutes") + ") - give start and end");

        const auto s0 = (juce::int64) std::llround (from * rate), n = (juce::int64) std::llround ((to - from) * rate);
        const auto loaded = transcription::loadResampled (*reader, s0, n, rate, 1);

        if (loaded.empty() || loaded[0].empty())
            return fail ("cannot read audio file: " + file.getFileName());

        const auto& mono = loaded[0];

        // ── Cuts (seconds from from) ──
        constexpr int most = 64;   // a sampler holds no more
        std::vector<slicing::Slice> slices;
        juce::Array<juce::var> hints;
        double bpm = 0.0;

        if (by == "onsets")
        {
            int dropped = 0;
            slices = slicing::byOnsets (mono, rate, (double) cmd.getProperty ("sensitivity", 0.5), most, dropped);

            if (dropped > 0)
                hints.add ("more hits than a sampler holds: the " + juce::String (dropped) + " weakest are not cut - slice a shorter range (start, end) or lower sensitivity");

            if (slices.size() < 2)
                return fail ("fewer than two hits found - raise sensitivity, or slice by pitch or beats");
        }
        else if (by == "pitch")
        {
            const auto low = transcription::loadResampled (*reader, s0, n, 16000.0, 1);
            slices = slicing::byPitch (mono, rate, low.empty() ? std::vector<float>() : low[0]);

            if (slices.size() < 2)
                return fail ("fewer than two notes found - slicing by pitch needs a single voice (melody, bass, vocals); use onsets or beats for chords and drums");
        }
        else
        {
            const double step = (double) cmd.getProperty ("beats", 1.0), length = to - from;
            std::vector<double> times;

            if (cmd.hasProperty ("bpm"))
            {
                bpm = (double) cmd.getProperty ("bpm", 120.0);
                const double first = (double) cmd.getProperty ("firstBeat", 0.0), every = step * 60.0 / bpm;

                if (first < 0.0 || first >= sourceLength)
                    return fail ("firstBeat must lie in the source (seconds from its start)");

                for (double t = first - start; t < length; t += every)
                    if (t > -1.0e-6)
                        times.push_back (t);
            }
            else if (ac != nullptr)
            {
                // The clip lies in the song: cut on its beats
                auto& edit = *ctx.edit;
                const double clipStart = ac->getPosition().getStart().inSeconds(), clipLength = ac->getPosition().getLength().inSeconds();
                const double b0 = secondsToBeats (edit, 0.0, clipStart);
                double b = std::abs (b0 - std::round (b0)) < 0.02 ? b0 : std::ceil (b0);
                bpm = edit.tempoSequence.getTempoAt (ac->getPosition().getStart()).getBpm();

                for (;; b += step)
                {
                    const double t = beatsToSeconds (edit, clipStart, b - b0);

                    if (t >= clipLength - 1.0e-3)
                        break;

                    if (const double s = clipSourceTime (*ac, t) - from; s > -1.0e-3 && s < length)
                        times.push_back (juce::jmax (0.0, s));
                }
            }
            else
            {
                const auto t = analysis::detectTempo (analysis::computeFeatures (analysis::loadMono (*reader, s0, n)));

                if (! t.valid || t.beats.size() < 2)
                    return fail ("no steady pulse found (needs at least 4 s with clear hits) - give bpm (and firstBeat)");

                bpm = t.bpm;
                const double period = 60.0 / t.bpm;
                const bool bars = std::abs (std::fmod (step, (double) t.beatsPerBar)) < 1.0e-6;
                size_t anchor = 0;

                if (bars && ! t.downbeats.empty())
                    while (anchor + 1 < t.beats.size() && t.beats[anchor] < t.downbeats.front() - 0.5 * period)
                        ++anchor;

                // Follow the beats heard, between them in a straight line
                for (double b = (double) anchor;; b += step)
                {
                    const auto i = (size_t) b;
                    const double s = i + 1 < t.beats.size() ? t.beats[i] + (b - (double) i) * (t.beats[i + 1] - t.beats[i])
                                                            : t.beats.back() + (b - (double) (t.beats.size() - 1)) * period;

                    if (s >= length)
                        break;

                    times.push_back (s);
                }

                if (t.confidence < 0.4)
                    hints.add ("weak pulse - the tempo is a guess; give bpm and firstBeat if the cuts sit wrong");
            }

            if ((int) times.size() > most + 1)
                return fail (juce::String ((int) times.size()) + " slices, a sampler holds at most " + juce::String (most) + " - use more beats per slice or a shorter range (start, end)");

            slices = slicing::atTimes (mono, rate, times);

            if (slices.size() < 2)
                return fail ("the source is shorter than two slices - use fewer beats per slice");
        }

        if ((int) slices.size() > most)
            return fail (juce::String ((int) slices.size()) + " slices, a sampler holds at most " + juce::String (most) + " - slice a shorter range (start, end)");

        const int note = (int) cmd.getProperty ("note", juce::jmin (36, 128 - (int) slices.size()));

        if (note + (int) slices.size() > 128)
            return fail (juce::String ((int) slices.size()) + " slices from key " + juce::String (note) + " end above key 127 - use a lower note");

        const auto media = sampleFileFor (ctx, file.getFullPathName(), err);

        if (err.isNotEmpty())
            return fail (err);

        // ── Replace the assignment ──
        while (sp->getNumSounds() > 0)
            sp->removeSound (sp->getNumSounds() - 1);

        juce::Array<juce::var> list;
        auto r3 = [] (double v) { return std::round (v * 1000.0) / 1000.0; };

        for (int i = 0; i < (int) slices.size(); ++i)
        {
            const auto& s = slices[(size_t) i];
            const auto pitch = s.pitch >= 0 ? sound::noteName (440.0 * std::pow (2.0, (s.pitch - 69) / 12.0)) : juce::String();
            const auto name = base + " " + juce::String (i + 1) + (pitch.isNotEmpty() ? " " + pitch : juce::String());

            if (auto e = sp->addSound (media.getFullPathName(), name, from + s.start, s.end - s.start, gainDb); e.isNotEmpty())
                return fail (e);

            const auto idx = sp->getNumSounds() - 1;
            sp->setSoundParams (idx, note + i, note + i, note + i);
            sp->setSoundGains (idx, gainDb, pan);
            sp->setSoundOpenEnded (idx, true);
            sp->setSoundGroups (idx, 0, 1);   // a slice stops the one before

            auto* o = new juce::DynamicObject();
            o->setProperty ("note", note + i);
            o->setProperty ("name", name);
            o->setProperty ("start", r3 (start + s.start));
            o->setProperty ("length", r3 (s.end - s.start));

            if (s.pitch >= 0)
                o->setProperty ("pitch", s.pitch);

            list.add (juce::var (o));
        }

        sp->flushPendingUpdates();

        auto* params = new juce::DynamicObject();
        params->setProperty ("plugin", id);
        params->setProperty ("param", id);
        params->setProperty ("by", by);
        params->setProperty ("source", base);
        params->setProperty ("samples", list.size());
        recordNodeAction (ctx, "process", "sliceSample", juce::var (params), {}, true);

        auto r = resultObj (true, { { "plugin", id }, { "by", by }, { "file", media.getFullPathName() }, { "slices", list } });

        if (bpm > 0.0)
            r.getDynamicObject()->setProperty ("bpm", std::round (bpm * 10.0) / 10.0);

        if (! hints.isEmpty())
            r.getDynamicObject()->setProperty ("hints", hints);

        return r;
    }

    juce::var opListSamples (DawdContext& ctx, const juce::var& cmd)
    {
        juce::String id, err;
        auto* sp = samplerFor (ctx, cmd, id, err);

        if (sp == nullptr)
            return resultObj (false, { { "error", err } });

        sp->flushPendingUpdates();
        return resultObj (true, { { "plugin", id }, { "samples", samplesOf (*sp) } });
    }
}

