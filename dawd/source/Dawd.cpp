#include "Dawd.h"
#include "Routing.h"
#include "EngineHelpers.h"
#include "BlastFurnace.h"
#include "Feedback.h"
#include "ClipLevel.h"
#include "InstrumentLayers.h"
#include "Furnace.h"
#include "Girder.h"
#include "Hearth.h"
#include "HitShaper.h"
#include "ExternalMidi.h"
#include "Limiter.h"
#include "Saturator.h"
#include "Ember.h"
#include "ToneDrive.h"
#include "CrestClipper.h"
#include "Gravel.h"
#include "Sidechain.h"

#include "HeadlessUIBehaviour.h"
#include "PluginWindows.h"
#include "PluginSandbox.h"
#include "Ripple.h"
#include "Sway.h"
#include "Prowl.h"
#include "TwinProwl.h"
#include "Eddy.h"
#include "Clangor.h"
#include "Flank.h"
#include "Guise.h"
#include "Rung.h"
#include "Modular.h"
#include "SplitFlank.h"
#include "Relay.h"
#include "Oxbow.h"
#include "Skein.h"
#include "Encore.h"
#include "Refrain.h"
#include "Sheen.h"
#include "Broadsheet.h"
#include "Rotunda.h"
#include "Shard.h"
#include "Stairwell.h"
#include "LiveLoudness.h"
#include "LiveAnalyzer.h"
#include "Link.h"

namespace dawd
{
    juce::var resultObj (bool ok, std::initializer_list<std::pair<juce::Identifier, juce::var>> props)
    {
        auto o = new juce::DynamicObject();
        o->setProperty ("ok", ok);

        for (auto& p : props)
            o->setProperty (p.first, p.second);

        return juce::var (o);
    }

    // One line: replies and event log without indentation — with indentation
    // the state of an agent project was 257 instead of 131 KB, and
    // events.jsonl was not JSONL (one entry across many lines)
    juce::String jsonText (const juce::var& v)
    {
        return juce::JSON::toString (v, true);
    }

    namespace
    {
        // dawd needs only 2+2 channels: the default request (512 channels) makes
        // PipeWire open 128 channels. Without its own description Tracktion
        // groups the maximum channels reported by the device (128 here) into 64
        // wave pairs — 63 ghost pairs — and writes the layout as
        // audiosettings_* into Settings.xml, from where it would load again on
        // every start. So request 2+2 explicitly and describe the wave devices
        // ourselves; then nothing is loaded or saved.
        // Engine settings (Settings.xml: audio device, device type, MIDI)
        // in the --config folder instead of always ~/.config/unidaw — otherwise
        // the suite, measuring tools and dawds from other branches share one
        // file (a JACK trial run took the device away from everyone else this
        // way on 2026-10-16).
        // The cache folder follows (PropertyStorage::getAppCacheFolder).
        // audio_device_setup also stays in memory only: a JACK setup in the
        // file would make the next start with the same --config from a build
        // without JACK start without an audio device (sampleRate 0).
        struct DawdPropertyStorage : public te::PropertyStorage
        {
            DawdPropertyStorage (const juce::String& appName, const juce::File& dir)
                : te::PropertyStorage (appName), folder (dir) {}

            juce::File getAppPrefsFolder() override
            {
                folder.createDirectory();
                return folder;
            }

            std::unique_ptr<juce::XmlElement> getXmlProperty (te::SettingID setting) override
            {
                if (setting == te::SettingID::audio_device_setup)
                    return deviceSetup != nullptr ? std::make_unique<juce::XmlElement> (*deviceSetup) : nullptr;

                return te::PropertyStorage::getXmlProperty (setting);
            }

            void setXmlProperty (te::SettingID setting, const juce::XmlElement& xml) override
            {
                if (setting == te::SettingID::audio_device_setup)
                    deviceSetup = std::make_unique<juce::XmlElement> (xml);
                else
                    te::PropertyStorage::setXmlProperty (setting, xml);
            }

            void removeProperty (te::SettingID setting) override
            {
                if (setting == te::SettingID::audio_device_setup)
                    deviceSetup.reset();

                // also from the file: clear leftovers from earlier starts
                te::PropertyStorage::removeProperty (setting);
            }

            // Test instance (midiLoopbackOnly): every MIDI port except the
            // loopback loads as disabled — the engine creates new devices
            // enabled and opens them right away, this setting is the only
            // thing it reads before opening
            std::unique_ptr<juce::XmlElement> getXmlPropertyItem (te::SettingID setting, juce::StringRef item) override
            {
                auto xml = te::PropertyStorage::getXmlPropertyItem (setting, item);

                if (midiLoopbackOnly && (setting == te::SettingID::midiin || setting == te::SettingID::midiout)
                     && ! (setting == te::SettingID::midiin ? isTestMidiInput (item) : isMidiLoopbackPort (item)))
                {
                    if (xml == nullptr)
                        xml = std::make_unique<juce::XmlElement> ("SETTINGS");

                    xml->setAttribute ("enabled", false);
                }

                return xml;
            }

            juce::File folder;
            std::unique_ptr<juce::XmlElement> deviceSetup;
            bool midiLoopbackOnly = false;
        };

        struct DawdEngineBehaviour : public te::EngineBehaviour
        {
            bool autoInitialiseDeviceManager() override { return false; }
            te::EditLimits getEditLimits() override     { return editLimits(); }

            // Load progress: report external plugins one by one (the expensive
            // steps when loading a node) — behaviour like the base class
            bool shouldLoadPlugin (te::ExternalPlugin& p) override
            {
                if (auto* s = engineLoadStatus())
                    s->pluginStarting (p.desc.name);

                return te::EngineBehaviour::shouldLoadPlugin (p);
            }

            void doAdditionalInitialisation (te::ExternalPlugin& p) override
            {
                if (auto* s = engineLoadStatus())
                    s->pluginLoaded();

                // Delete the instance right away on teardown: otherwise the
                // engine deletes one per 100 ms tick, node switches block the
                // ticks, and with fast switching instances piled up (sound
                // matching 12: 38 MB per switch, 4.2 GB after 140 switches).
                // dawd has no plugin windows, which the delayed deletion is
                // meant for.
                p.setDeletesPluginInstanceSynchronously (true);
            }

            // The engine computes warp markers (warpClip) in real time during
            // playback (patch tracktion-warp-realtime)
            std::vector<std::pair<te::TimePosition, te::TimePosition>> getWarpPointsForClip (const te::AudioClipBase& ac) override
            {
                return realtimeWarpPoints (ac);
            }

            // Controller profiles: the engine would start all of them (default
            // true); unidaw registers its own Mackie profile (Mackie.cpp)
            ControlSurfaces getDesiredControlSurfaces() override
            {
                ControlSurfaces none;
                none.mackieMCU = none.mackieC4 = none.iconProG2 = none.tranzport = false;
                none.alphaTrack = none.remoteSL = none.remoteSLCompact = none.automap = false;
                return none;
            }

            // Ableton Link steers live playback block by block (audio thread;
            // patch tracktion-playback-block-hook)
            void playbackBlockStarted (te::EditPlaybackContext& epc, te::TimePosition pos) override
            {
                linkPlaybackBlock (epc, pos);
            }

            bool isDescriptionOfWaveDevicesSupported() override { return true; }

            void describeWaveDevices (std::vector<te::WaveDeviceDescription>& devices,
                                      juce::AudioIODevice& device, bool isInput) override
            {
                devices.clear();

                auto numChannels = juce::jmin (2, (isInput ? device.getInputChannelNames()
                                                           : device.getOutputChannelNames()).size());

                if (numChannels > 0)
                    devices.push_back (te::WaveDeviceDescription::withNumChannels ({}, 0, (uint32_t) numChannels, true));
            }
        };

        // UNIDAW_AUDIO=jack: JACK instead of ALSA, meant for pipewire-jack
        // (start with pw-jack, block size via PIPEWIRE_QUANTUM=64/48000). Over
        // JACK the latency of the PipeWire ALSA plugin goes away: pass-through
        // on the Fireface UC at 64 frames 8.9 instead of 11.7 ms. JACK
        // "devices" are JACK clients; output UNIDAW_JACK_OUT (default the
        // loopback "Fireface UC Output 1/2", the older name "Fireface UC
        // Ausgang 1/2" still counts), input UNIDAW_JACK_IN (default
        // the raw channels of the UC, of which 1/2). This is given as the setup
        // that DeviceManager::initialise loads (DawdPropertyStorage: memory
        // only).
        void selectAudioApi (te::Engine& engine)
        {
            auto& storage = engine.getPropertyStorage();

            if (! juce::SystemStats::getEnvironmentVariable ("UNIDAW_AUDIO", {}).equalsIgnoreCase ("jack"))
            {
                storage.removeProperty (te::SettingID::audio_device_setup);
                return;
            }

            std::unique_ptr<juce::AudioIODeviceType> jack (juce::AudioIODeviceType::createAudioIODeviceType_JACK());

            if (jack == nullptr)
            {
                std::cerr << "[audio] UNIDAW_AUDIO=jack, aber unidaw ist ohne JACK gebaut (jack/jack.h fehlte)\n";
                storage.removeProperty (te::SettingID::audio_device_setup);
                return;
            }

            jack->scanForDevices();
            auto outs = jack->getDeviceNames (false);
            auto ins = jack->getDeviceNames (true);

            auto pick = [] (const juce::StringArray& names, const juce::String& wanted,
                            std::function<bool (const juce::String&)> fallback)
            {
                if (names.contains (wanted))
                    return wanted;

                for (auto& n : names)
                    if (fallback (n))
                        return n;

                return names.isEmpty() ? juce::String() : names[0];
            };

            auto out = pick (outs, juce::SystemStats::getEnvironmentVariable ("UNIDAW_JACK_OUT", "Fireface UC Output 1/2"),
                             [] (const juce::String& n) { return n.startsWith ("Fireface UC Output 1/2")
                                                              || n.startsWith ("Fireface UC Ausgang 1/2"); });
            auto in = pick (ins, juce::SystemStats::getEnvironmentVariable ("UNIDAW_JACK_IN", {}),
                            [] (const juce::String& n) { return n.startsWith ("Fireface UC Mac") && n.contains ("Multichannel"); });

            std::cerr << "[audio] JACK: Ausgang \"" << out << "\", Eingang \"" << in << "\"\n";

            juce::XmlElement setup ("DEVICESETUP");
            setup.setAttribute ("deviceType", "JACK");
            setup.setAttribute ("audioOutputDeviceName", out);
            setup.setAttribute ("audioInputDeviceName", in);
            storage.setXmlProperty (te::SettingID::audio_device_setup, setup);
        }
    }

    namespace
    {
        // Add the background state every 500 ms (jobs run on their own
        // threads, their list belongs to the message thread)
        struct BackgroundStatusTimer : public juce::Timer
        {
            DawdContext& ctx;
            explicit BackgroundStatusTimer (DawdContext& c) : ctx (c) {}
            void timerCallback() override { updateBackgroundStatus (ctx); }
        };
    }

    DawdContext::DawdContext (const juce::String& appName, bool openAudio, const juce::File& prefsDir,
                              bool loopbackOnly)
    : engine (std::make_unique<te::Engine> (std::make_unique<DawdPropertyStorage> (appName, prefsDir),
               std::make_unique<HeadlessUIBehaviour>(), std::make_unique<DawdEngineBehaviour>())),
      midiLoopbackOnly (loopbackOnly)
    {
        // Test instance: real MIDI ports stay closed (before the first MIDI
        // scan in DeviceManager::initialise). Without a loopback the engine
        // would enable the first MIDI output on the first start — mark that
        // step as done.
        if (midiLoopbackOnly)
        {
            static_cast<DawdPropertyStorage&> (engine->getPropertyStorage()).midiLoopbackOnly = true;
            engine->getPropertyStorage().setProperty (te::SettingID::hasEnabledMidiDefaultDevs, true);
        }

        // Feedback edges of the routing matrix (before the first edit)
        registerFeedbackPlugins (*engine);
        registerClipLevelPlugin (*engine);   // level per MIDI clip
        registerLayerPlugins (*engine);      // instrument layers of a track
        registerFurnacePlugin (*engine);
        registerBlastFurnacePlugin (*engine);
        registerGirderPlugin (*engine);
        registerHearthPlugin (*engine);
        registerHitShaperPlugin (*engine);
        registerExternalMidiPlugin (*engine);
        registerLimiterPlugin (*engine);
        registerRipplePlugin (*engine);
        registerSwayPlugin (*engine);
        registerProwlPlugin (*engine);
        registerTwinProwlPlugin (*engine);
        registerEddyPlugin (*engine);
        registerClangorPlugin (*engine);
        registerFlankPlugin (*engine);
        registerGuisePlugin (*engine);
        registerRungPlugin (*engine);
        registerModularPlugins (*engine);
        registerSplitFlankPlugin (*engine);
        registerRelayPlugin (*engine);
        registerOxbowPlugin (*engine);
        registerSkeinPlugin (*engine);
        registerEncorePlugin (*engine);
        registerRefrainPlugin (*engine);
        registerSheenPlugin (*engine);
        registerBroadsheetPlugin (*engine);
        registerRotundaPlugin (*engine);
        registerShardPlugin (*engine);
        registerStairwellPlugin (*engine);
        registerSaturatorPlugin (*engine);
        registerEmberPlugin (*engine);
        registerToneDrivePlugin (*engine);
        registerCrestClipperPlugin (*engine);
        registerGravelPlugin (*engine);
        registerSidechainPlugins (*engine);

        // Plugin sandbox (switch UNIDAW_PLUGIN_SANDBOX): VST3 in host processes
        if (pluginSandboxRequested())
            installPluginSandbox (*engine);

        if (openAudio)
            selectAudioApi (*engine);

        // Throw old audiosettings_* layouts (64 ghost pairs from starts with
        // the engine default request) out of Settings.xml — with our own
        // wave device description they are dead, but would otherwise stay as
        // a file corpse.
        auto& props = engine->getPropertyStorage().getPropertiesFile();

        for (auto& key : juce::StringArray (props.getAllProperties().getAllKeys()))
            if (key.startsWith ("audiosettings_"))
                props.removeValue (key);

        // without a device: the Fireface stays free (long offline runs like
        // tools/profile_plugin.py next to driver work)
        if (openAudio)
        {
            engine->getDeviceManager().initialise (2, 2);

            // Live LUFS (levels) and muted blocks (overload): sees the finished
            // device output. UNIDAW_CPU_LIMIT_SIM: a tiny limit makes every
            // machine overloaded (test overload_flow)
            const auto sim = juce::SystemStats::getEnvironmentVariable ("UNIDAW_CPU_LIMIT_SIM", {}).getDoubleValue();
            auto meter = std::make_unique<LiveLoudness> (engine->getDeviceManager(), sim > 0.0 ? sim : LiveLoudness::cpuLimit);
            loudness = meter.get();
            engine->getDeviceManager().setGlobalOutputAudioProcessor (std::move (meter));
        }

        audioOpen = openAudio;
        // dawd builds plugin windows itself (PluginWindows.cpp); main sets
        // windows (real or --window-sim)
        static_cast<HeadlessUIBehaviour&> (engine->getUIBehaviour()).windowFactory
            = [this] (te::PluginWindowState& s) { return createPluginWindow (*this, s); };
        // Plugin sandbox: if a host dies, the window of its module closes in
        // dawd (it belonged to the dead process)
        setPluginHostLostHandler ([this] (juce::AudioPluginInstance& inst) { closeWindowOfLostHost (*this, inst); });
        playStop = std::make_unique<PlayStopTimer>();
        playStop->ctx = this;
        autoSave = std::make_unique<AutoSaveTimer>();
        autoSave->ctx = this;
        engineLoadStatus() = &load;
        loadTimer = std::make_unique<BackgroundStatusTimer> (*this);
        loadTimer->startTimer (500);
        startGoalHints (*this);

        // Monitoring: dawd plays back live through the device (input monitoring
        // before and during recording — requirement). The
        // wave outputs stay on.
    }

    void appendEvent (DawdContext& ctx, const juce::String& op, const juce::var& params, const juce::var& result)
    {
        auto entry = new juce::DynamicObject();
        entry->setProperty ("seq", ctx.nextSeq++);
        entry->setProperty ("ts", juce::Time::getCurrentTime().toISO8601 (true));
        entry->setProperty ("op", op);
        entry->setProperty ("params", params);
        entry->setProperty ("result", result);

        ctx.logFile.appendText (jsonText (juce::var (entry)) + "\n");
    }

    bool isRecording (DawdContext& ctx)
    {
        return ctx.edit != nullptr && ctx.edit->getTransport().isRecording();
    }

    juce::String songVersion (DawdContext& ctx)
    {
        auto v = ctx.edit != nullptr ? songVersionOf (*ctx.edit) : juce::String();
        return v.isEmpty() && ctx.tree ? "node-" + juce::String (ctx.tree->current) : v;
    }

    // Writes the edit of the current node; false if that failed
    static bool writeCurrentEdit (DawdContext& ctx)
    {
        auto& mutes = listeningMutes (ctx, *ctx.edit);

        if (! anyTrackSolo (*ctx.edit) && mutes.empty())
        {
            bool ok = false;
            te::EditFileOperations (*ctx.edit).save (false, true, false, [&ok] (bool saved) { ok = saved; });
            return ok;
        }

        // Solo and listening mute do not belong in the node: write a cleaned
        // copy in one step (like the undo state). Saving first and cleaning
        // afterwards left the file on disk briefly with solo/mute — a reader
        // (test, crash) saw the listening state.
        auto file = editFilePath (*ctx.edit);

        if (file == juce::File())
            return false;

        ctx.edit->getParameterControlMappings().saveToEdit();
        ctx.edit->flushState();
        auto state = ctx.edit->state.createCopy();
        applySavedListening (state, mutes);

        if (auto xml = state.createXml(); xml != nullptr && xml->writeTo (file))
        {
            ctx.edit->resetChangedStatus();
            return true;
        }

        std::cerr << "[save] cannot write " << file.getFullPathName() << "\n";
        return false;
    }

    static bool canWriteFolder (const TreeState& t)
    {
        return t.projectDir.isDirectory() && t.projectDir.hasWriteAccess();
    }

    void saveCurrentEdit (DawdContext& ctx)
    {
        ctx.load.setPhase ("saving");

        if (ctx.edit == nullptr || ctx.edit->isSaveInhibited())
            return;

        if (! ctx.tree)
        {
            writeCurrentEdit (ctx);
            return;
        }

        auto& t = *ctx.tree;

        if (! canWriteFolder (t))   // known before the song is turned into XML
        {
            t.editFailed = t.unsaved;
            return;
        }

        t.editFailed = ! writeCurrentEdit (ctx);

        if (! t.editFailed)
            t.unsaved = false;

        if (t.treeFailed)
            t.save();
    }

    juce::String notSaved (const TreeState& t)
    {
        const auto dir = t.projectDir.getFullPathName();
        juce::String reason, help;

        if (! t.projectDir.isDirectory())
        {
            reason = "its folder is gone: " + dir;
            help = "Put the folder back";
        }
        else if (! t.projectDir.hasWriteAccess())
        {
            reason = "no write access to " + dir;
            help = "Allow writing in this folder";
        }
        else if (t.editFailed || t.treeFailed)
        {
            const bool full = t.projectDir.getBytesFreeOnVolume() < 1024 * 1024;
            reason = (full ? "the disk is full: " : "cannot write in ") + dir;
            help = full ? "Free some space" : "Check the files in this folder";
        }
        else
        {
            return {};
        }

        return "This song cannot be saved: " + reason + ". Changes are lost when it closes. "
                 + help + ", then unidaw saves by itself.";
    }

    juce::String closeLosesChanges (DawdContext& ctx, const juce::var& cmd)
    {
        if (! ctx.tree || (bool) cmd.getProperty ("discard", false) || ! (ctx.tree->unsaved || ctx.tree->treeFailed))
            return {};

        auto text = notSaved (*ctx.tree);
        return text.isEmpty() ? text : text + " (treeClose {discard: true} closes it without the changes)";
    }

    const std::map<juce::String, bool>& listeningMutes (DawdContext& ctx, te::Edit& edit)
    {
        static const std::map<juce::String, bool> none;

        if (ctx.listenState.isValid() && ! (ctx.edit != nullptr && ctx.edit->state == ctx.listenState))
        {
            ctx.savedMute.clear();   // another edit loaded: its file holds the saved state
            ctx.listenState = {};
        }

        return &edit == ctx.edit.get() ? ctx.savedMute : none;
    }

    void listenMute (DawdContext& ctx, te::Track& track, bool on)
    {
        listeningMutes (ctx, *ctx.edit);
        ctx.listenState = ctx.edit->state;
        ctx.savedMute.emplace (track.itemID.toString(), track.isMuted (false));   // only the first value is the saved one
        track.setMute (on);
    }

    void forgetLaneListening (DawdContext& ctx, te::AudioTrack& lane)
    {
        listeningMutes (ctx, *ctx.edit);
        auto* head = laneGroupOf (lane) != nullptr ? laneGroupOf (lane) : &lane;

        for (auto* t : userTracks (*ctx.edit))
            if (t == head || laneGroupOf (*t) == head)
                ctx.savedMute.erase (t->itemID.toString());
    }

    ScopedListeningOff::ScopedListeningOff (DawdContext& ctx, te::Edit& edit)
    {
        auto& mutes = listeningMutes (ctx, edit);

        for (auto* t : te::getAllTracks (edit))
        {
            if (t->isSolo (false))
                soloed.add (t);

            if (auto it = mutes.find (t->itemID.toString()); it != mutes.end() && t->isMuted (false) != it->second)
                muted.add ({ t, t->isMuted (false) });
        }

        for (auto& t : soloed)
            t->setSolo (false);

        for (auto& [t, listening] : muted)
            t->setMute (! listening);
    }

    ScopedListeningOff::~ScopedListeningOff()
    {
        for (auto& t : soloed)
            t->setSolo (true);

        for (auto& [t, listening] : muted)
            t->setMute (listening);
    }

    namespace
    {
        // Bundles op sequences (agent batches, drags with coalesce) into one
        // save; a crash loses at most this window.
        constexpr int autosaveDelayMs = 400;
        constexpr int saveRetryMs = 3000;   // after a save that failed
    }

    void AutoSaveTimer::timerCallback()
    {
        if (ctx->addressDepth > 0)
            return;   // a parked project is swapped in: next round

        stopTimer();

        if (ctx->edit == nullptr || ! ctx->tree)
            return;

        if (isRecording (*ctx))
        {
            startTimer (autosaveDelayMs);   // save after the take
            return;
        }

        saveCurrentEdit (*ctx);

        if (ctx->tree->editFailed || ctx->tree->treeFailed)
            startTimer (saveRetryMs);
    }

    void scheduleAutosave (DawdContext& ctx)
    {
        // A parked project swapped in for one command saves right after it
        if (ctx.edit != nullptr && ctx.tree && ctx.addressDepth == 0)
            ctx.autoSave->startTimer (autosaveDelayMs);
    }

    void flushAutosave (DawdContext& ctx)
    {
        // Open plugin window: what was turned in the editor exists only in the
        // plugin — save on quit even without a planned autosave
        if (! ctx.autoSave->isTimerRunning() && openPluginWindowIds (ctx).isEmpty())
            return;

        ctx.autoSave->stopTimer();

        if (ctx.edit != nullptr && ctx.tree && ! isRecording (ctx))
            saveCurrentEdit (ctx);
    }

    void clearMeters (DawdContext& ctx)
    {
        for (auto& [id, m] : ctx.meters)
            if (m.measurer != nullptr && m.client != nullptr)
                m.measurer->removeClient (*m.client);

        ctx.meters.clear();
        detachLiveScopes (ctx);
    }

    void updateSessionFile (DawdContext& ctx)
    {
        // Only the active project; a parked one swapped in does not count
        if (ctx.sessionFile == juce::File() || ctx.addressDepth > 0)
            return;

        auto dir = ctx.tree ? ctx.tree->projectDir.getFullPathName() : juce::String();

        if (dir == ctx.sessionDir)
            return;

        ctx.sessionDir = dir;
        auto o = new juce::DynamicObject();
        o->setProperty ("dir", dir);
        ctx.sessionFile.replaceWithText (jsonText (juce::var (o)));
    }

    juce::String readSessionDir (const juce::File& sessionFile)
    {
        if (! sessionFile.existsAsFile())
            return {};

        return juce::JSON::parse (sessionFile.loadFileAsString()).getProperty ("dir", {}).toString();
    }

    void releaseIdleGraph (DawdContext& ctx)
    {
        if (ctx.edit == nullptr)
            return;

        auto& tc = ctx.edit->getTransport();
        bool armed = false;

        for (auto in : ctx.edit->getAllInputDevices())
            for (auto t : in->getTargets())
                armed = armed || in->isRecordingEnabled (t);

        const auto now = juce::Time::getMillisecondCounter();

        // Diagnostics: recording ended without
        // record off — log once per take
        if (! ctx.armedTakes.empty() && ! tc.isRecording() && ctx.loggedTakeEnd != ctx.armedTakes.data())
        {
            ctx.loggedTakeEnd = ctx.armedTakes.data();
            std::cerr << "[record] recording ended without stop: position "
                      << tc.getPosition().inSeconds() << " s, playing " << (int) tc.isPlaying()
                      << ", armed " << (int) armed << "\n";
        }

        // MTC chase: the input instance of the graph reads the timecode
        const bool chasing = ctx.edit->isTimecodeSyncEnabled();

        if (tc.isPlaying() || tc.isRecording() || ctx.monitorOn || armed || chasing || ctx.lastAudioUse == 0)
        {
            ctx.lastAudioUse = now;
            return;
        }

        if (tc.isPlayContextActive() && now - ctx.lastAudioUse >= 20000)
        {
            tc.freePlaybackContext();
            std::cerr << "[audio] idle: playback graph released\n";
        }
    }

    void disarmRecording (DawdContext& ctx)
    {
        for (auto in : ctx.edit->getAllInputDevices())
            for (auto t : in->getTargets())
                in->setRecordingEnabled (t, false);
    }

    juce::File editFilePath (const te::Edit& edit)
    {
        return edit.editFileRetriever ? edit.editFileRetriever() : juce::File();
    }

    void bindEditResolver (DawdContext& ctx, const juce::File& editFile)
    {
        if (ctx.edit == nullptr || editFile == juce::File())
            return;

        ctx.edit->editFileRetriever = [editFile] { return editFile; };
        ctx.edit->filePathResolver = [editFile] (const juce::String& p) -> juce::File
        {
            if (juce::File::isAbsolutePath (p))
                return juce::File (p);

            // getRelativePathFrom builds the path depending on whether the edit
            // file already existed at insertion, against the full path (file as
            // a level) or against the parent directory. One level of difference
            // — try both, the resolvable variant wins.
            auto viaChild = editFile.getChildFile (p);

            if (viaChild.existsAsFile())
                return viaChild;

            return editFile.getSiblingFile (p);
        };
    }

    namespace
    {
        // External plugins in the edit (VST3/LV2: PLUGIN type="vst") — the total
        // for the loading bar; built-in ones load without a message from the engine
        int countExternalPlugins (const juce::File& editFile)
        {
            auto text = editFile.loadFileAsString();
            int n = 0;

            for (int i = text.indexOf ("type=\"vst\""); i >= 0; i = text.indexOf (i + 1, "type=\"vst\""))
                ++n;

            return n;
        }
    }

    void updateBackgroundStatus (DawdContext& ctx)
    {
        juce::Array<juce::var> bg;

        for (auto& [id, j] : ctx.jobs->jobs)
            if (! j->done)
                bg.add (resultObj (true, { { "kind", "job" }, { "id", id }, { "op", j->kind },
                                           { "progress", std::round ((double) j->progress * 1000.0) / 1000.0 } }));

        if (ctx.library != nullptr)
        {
            auto p = ctx.library->sounds().progress();

            if (p.running)
                bg.add (resultObj (true, { { "kind", "soundIndex" }, { "done", p.done }, { "total", p.total } }));
        }

        for (auto& v : bg)
            v.getDynamicObject()->removeProperty ("ok");

        ctx.load.setBackground (bg);
    }

    void loadNodeEdit (DawdContext& ctx, const juce::File& editFile, bool keepListening)
    {
        // Listening state per track name: solo and a mute that differs from
        // the saved one. Not in the node file, so it is taken over by hand.
        std::map<juce::String, bool> soloByName, muteByName;

        if (keepListening && ctx.edit != nullptr)
        {
            const auto& mutes = listeningMutes (ctx, *ctx.edit);

            for (auto* t : te::getAllTracks (*ctx.edit))
            {
                if (t->isSolo (false))
                    soloByName[t->getName()] = true;

                if (auto it = mutes.find (t->itemID.toString()); it != mutes.end() && t->isMuted (false) != it->second)
                    muteByName[t->getName()] = t->isMuted (false);
            }
        }

        ctx.recordedTakes.clear();
        ctx.deletedClips.clear();

        // Load progress: count external plugins (one per PLUGIN type="vst"), the
        // engine reports each when loading (DawdEngineBehaviour)
        const auto external = countExternalPlugins (editFile);
        ctx.load.setPhase (external > 0 ? "plugins" : "node edit", external);
        // Open plugin windows close with the old edit — in the same
        // project (branch, checkout, undo) they reopen in the new one
        const auto windowIds = openPluginWindowIds (ctx);
        ctx.edit = te::loadEditFromFile (*ctx.engine, editFile);
        bindEditResolver (ctx, editFile);

        if (ctx.edit != nullptr)
        {
            ctx.load.setPhase ("routing");
            midiSyncApply (ctx);
            relinkKitSamples (*ctx.edit);   // kit of the running binary (2026-11-23)
            ensureRouting (*ctx.edit);
            applySectionTempos (*ctx.edit);
            refreshAutoCrossfades (*ctx.edit);
            syncClipLevels (*ctx.edit);
            playWarpSources (*ctx.edit);
            renderReversedCopies (*ctx.edit);
            ctx.load.setPhase ("samples");
            settlePlugins (*ctx.edit);   // sampler sounds right away, not only after the message loop
            reopenPluginWindows (ctx, windowIds);

            for (auto* t : te::getAllTracks (*ctx.edit))
            {
                if (soloByName.count (t->getName()) > 0)
                    t->setSolo (true);

                if (auto it = muteByName.find (t->getName()); it != muteByName.end() && t->isMuted (false) != it->second)
                    listenMute (ctx, *t, it->second);
            }
        }
    }

    int recordNodeAction (DawdContext& ctx, const juce::String& kind, const juce::String& op,
                          const juce::var& params, const juce::String& file, bool coalesce)
    {
        if (! ctx.tree)
            return 0;

        if (coalesce)
            if (auto* n = ctx.tree->find (ctx.tree->current); n != nullptr && ! n->actions.isEmpty())
            {
                auto& last = n->actions.getReference (n->actions.size() - 1);

                if (last.kind == kind && last.op == op
                    && last.params.getProperty ("track", {}) == params.getProperty ("track", {})
                    && last.params.getProperty ("name", {}) == params.getProperty ("name", {})
                    && last.params.getProperty ("param", {}) == params.getProperty ("param", {})
                    && last.params.getProperty ("plugin", {}) == params.getProperty ("plugin", {})
                    && last.params.getProperty ("group", {}) == params.getProperty ("group", {}))
                {
                    last.params = params;
                    last.file = file;
                    last.created = juce::Time::getCurrentTime().toISO8601 (true);
                    ctx.tree->save();
                    return last.id;
                }
            }

        auto a = ctx.tree->appendAction (ctx.tree->current, kind, op, params, file);
        ctx.tree->save();
        return a.id;
    }

    void recordAutoSection (DawdContext& ctx, const juce::var& newSection)
    {
        if (newSection.isVoid())
            return;

        auto params = new juce::DynamicObject();
        params->setProperty ("name", newSection.getProperty ("name", {}));
        params->setProperty ("auto", true);
        recordNodeAction (ctx, "collect", "addSection", juce::var (params));
    }

    bool removeNodeAction (DawdContext& ctx, int actionId)
    {
        if (! ctx.tree)
            return false;

        auto* n = ctx.tree->find (ctx.tree->current);

        if (n == nullptr)
            return false;

        for (int i = 0; i < n->actions.size(); ++i)
            if (n->actions.getReference (i).id == actionId)
            {
                n->actions.remove (i);
                ctx.tree->save();
                return true;
            }

        return false;
    }

    bool isAncestorOf (const TreeState& t, int ancestor, int id)
    {
        for (auto cur = t.find (id); cur != nullptr && cur->parent != 0; cur = t.find (cur->parent))
            if (cur->parent == ancestor)
                return true;

        return false;
    }
}
