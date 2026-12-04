#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include <optional>
#include <map>
#include <algorithm>
#include <vector>

#include "TreeState.h"
#include "SampleLibrary.h"
#include "Jobs.h"
#include "Capture.h"
#include "LoadStatus.h"

namespace te = tracktion;

// Shared base of dawd: context, result/logger helpers, edit and
// recording state. The ops themselves live in ops/ and run through the
// op registry (OpRegistry.h), which also holds guards and versioning.
namespace dawd
{
    using namespace te::literals;

    juce::var resultObj (bool ok, std::initializer_list<std::pair<juce::Identifier, juce::var>> props = {});
    juce::String jsonText (const juce::var& v);

    struct DawdContext;
    class LiveLoudness;

    // Stops playback when the playhead reaches the end (play through
    // once, no loop). playEnd < 0 switches the timer off.
    struct PlayStopTimer : public juce::Timer
    {
        DawdContext* ctx = nullptr;
        void timerCallback() override;
    };

    // Saves the edit of the current node shortly after the last mutation
    // (batched). A crash, e.g. in a plugin, would otherwise lose everything
    // since the last node change. Postponed while recording.
    struct AutoSaveTimer : public juce::Timer
    {
        DawdContext* ctx = nullptr;
        void timerCallback() override;
    };

    // An armed lane: index in the track array, its target track (for the
    // + button) and the input type. Multi-track record carries one entry
    // per lane.
    struct ArmedTake
    {
        int laneIndex = -1;
        int targetIndex = -1;
        bool midi = false;
    };

    // A deleted clip for undoDelete: the deleteClip action (its id
    // is the token), the track (EditItemID, indexes shift) and
    // the clip state as a ValueTree copy.
    struct DeletedClip
    {
        int actionId = 0;
        te::EditItemID trackId;
        juce::ValueTree state;
    };

    // Level client on a LevelMeasurer (levels poll). The measurer holds
    // raw pointers to its clients, so executeOp unregisters all clients before every
    // mutating op (clearMeters); no op can delete a track
    // or edit that still has a registered client. The next poll
    // registers again.
    struct MeterEntry
    {
        te::LevelMeasurer* measurer = nullptr;
        std::unique_ptr<te::LevelMeasurer::Client> client;
    };

    struct UndoHistory;   // Undo.cpp
    struct InterfaceBackend;   // Interface.h
    struct PluginWindows;      // PluginWindows.h

    // Loads the interface mix of the project as soon as the device appears
    // (again) (ops/Interface.cpp)
    // Free the audio graph when idle: after 20 s without playback,
    // recording, monitor and armed track. Otherwise all plugins keep running even
    // when stopped (field test 1e: ~60 % CPU, at a 64-frame block
    // dropouts in any other playback). Play, monitor and arm create
    // the graph again. Called from the interface timer (2 s).
    void releaseIdleGraph (DawdContext&);

    struct InterfaceTimer : public juce::Timer
    {
        DawdContext* ctx = nullptr;
        void timerCallback() override;
    };

    struct DawdContext
    {
        // openAudio = false (--no-audio): do not open an audio/MIDI device;
        // offline render and analysis work, playback and recording do not.
        // prefsDir: folder of the engine settings (Settings.xml), the
        // --config directory, so test and measurement instances do not share the settings
        // of the developer instance
        DawdContext (const juce::String& appName, bool openAudio, const juce::File& prefsDir);

        std::unique_ptr<te::Engine> engine;
        // Editor windows of the modules (pluginWindow): real or --window-sim.
        // Before edit: windows close with the edit and report their position here
        std::shared_ptr<PluginWindows> windows;
        std::unique_ptr<te::Edit> edit;
        std::optional<TreeState> tree;
        std::unique_ptr<SampleLibrary> library;   // findSamples; <config>/libraries.json
        // Hints of an analysis op about material from folders without analysis
        // (licence); executeOp puts them into the reply as licenceNote
        juce::StringArray licenceNotes;
        juce::File configDir;                      // --config (libraries, presets, recipe drafts)
        juce::File recipesDir;                     // --recipes: checked recipes (repo recipes/)
        std::unique_ptr<JobList> jobs = std::make_unique<JobList>();   // separateStems, jobStatus
        std::unique_ptr<SystemCapture> capture = std::make_unique<SystemCapture>();   // capture (pw-record)
        juce::File logFile;
        int nextSeq = 1;
        int stateVersion = 0;
        std::vector<ArmedTake> armedTakes;  // armed lanes of the running recording
        const void* loggedTakeEnd = nullptr; // diagnostics: take end already logged without stop
        juce::String pendingTakeSection;    // take section, applies to all lanes
        bool monitorOn = false;
        juce::uint32 lastAudioUse = 0;      // releaseIdleGraph: last played/recorded/monitored/armed
        std::vector<DeletedClip> deletedClips;  // undoDelete, valid in the loaded edit
        std::vector<std::vector<te::EditItemID>> recordedTakes;
        double playEnd = -1;
        std::unique_ptr<PlayStopTimer> playStop;
        std::unique_ptr<AutoSaveTimer> autoSave;
        std::map<juce::String, MeterEntry> meters;   // track ItemID -> client (levels)
        std::vector<std::unique_ptr<te::LevelMeasurer::Client>> retiredMeterClients;
        // Live LUFS at the main output (LiveLoudness.h): owned by the
        // DeviceManager (global output processor), nullptr without a device
        LiveLoudness* loudness = nullptr;
        std::shared_ptr<UndoHistory> undoHistory;   // Undo.h, shared_ptr: type is incomplete here

        // Listening mute (decision 2026-10-20): saved mute value per track
        // (ItemID) while trackMix overrides it for listening. Applies only to
        // the edit with this state (the reference holds it uniquely); a
        // freshly loaded edit has the saved state again.
        juce::ValueTree listenState;
        std::map<juce::String, bool> savedMute;

        // Load status for GET /progress (LoadStatus.h): running op, phase,
        // plugin i of n, background; readable from the HTTP thread while the
        // message thread is still working
        LoadStatus load;
        std::unique_ptr<juce::Timer> loadTimer;   // carries the background over (Dawd.cpp)

        // Session file (--session): holds the open project folder so that
        // a restart after a crash opens the project again. Empty without the
        // flag; test instances remember nothing.
        juce::File sessionFile;
        juce::String sessionDir;    // last written to the session file

        // Input display (inputLevel, display poll): level client on the
        // LevelMeasurer of the wave input (stays on the old measurer after a device rebuild
        // and is registered again on the new one) and the
        // name of the active system input, cached (wpctl is a process).
        te::LevelMeasurer::Client inputMeter;
        te::InputDevice* inputMeterDevice = nullptr;
        juce::String systemSource;
        juce::int64 systemSourceTime = 0;

        // Audio interface (interfaceState/setInterface): ALSA or simulated
        // (--interface-sim); ifaceAppliedToken = device whose mix of the
        // open project is loaded ("" = pending)
        std::shared_ptr<InterfaceBackend> iface;
        juce::String ifaceAppliedToken;
        std::unique_ptr<InterfaceTimer> ifaceTimer;

        // Audio settings (ops/Audio.cpp): buffer size global (audio.json
        // in the --config folder, 0 = default), rate and recording bit depth per song
        // (tree.json). Under JACK dawd switches PipeWire (clock.force-*) and
        // remembers what it set; only that is reset.
        bool audioOpen = false;
        int bufferSetting = 0;
        int forcedRate = 0, forcedQuantum = 0;
        double deviceRate = 0; int deviceBuffer = 0;   // ALSA: start values, apply at 0
    };

    // Take the background (jobs, sound analysis) into the load status;
    // message thread (executeOp, timer)
    void updateBackgroundStatus (DawdContext& ctx);

    void appendEvent (DawdContext& ctx, const juce::String& op, const juce::var& params, const juce::var& result);

    bool isRecording (DawdContext& ctx);
    void saveCurrentEdit (DawdContext& ctx);

    // Solo and mute are listening aids (decision 2026-10-20): not in the
    // node file, undo state or render. listeningMutes: ItemID -> saved
    // mute value in the open edit (empty for every other edit).
    const std::map<juce::String, bool>& listeningMutes (DawdContext& ctx, te::Edit& edit);
    void listenMute (DawdContext& ctx, te::Track& track, bool on);   // trackMix mute
    void forgetLaneListening (DawdContext& ctx, te::AudioTrack& lane);   // lane choice sets mute as structure

    // For the duration of a render/measurement: no solo, mute as
    // saved. Create after ScopedRenderStatus (device free, not audible).
    struct ScopedListeningOff
    {
        ScopedListeningOff (DawdContext& ctx, te::Edit& edit);
        ~ScopedListeningOff();

        juce::Array<te::Track::Ptr> soloed;
        juce::Array<std::pair<te::Track::Ptr, bool>> muted;   // track, listening value
    };

    // Autosave: schedule after a successful mutating op (executeOp),
    // write a pending save at once before quitting (quit, signal).
    void scheduleAutosave (DawdContext& ctx);
    void flushAutosave (DawdContext& ctx);

    // Unregister all level clients (before mutations, on quit)
    void clearMeters (DawdContext& ctx);

    // Bring the session file up to date with the open project folder (after every op;
    // writes only on change, empty dir = no project open).
    void updateSessionFile (DawdContext& ctx);
    juce::String readSessionDir (const juce::File& sessionFile);

    // Reset record-enabled: transport stop does not clean up; with
    // recordEnabled MonitorMode::automatic stays live permanently
    // (isRecordingActive asks recordEnabled) and the mic keeps feeding.
    void disarmRecording (DawdContext& ctx);

    void bindEditResolver (DawdContext& ctx, const juce::File& editFile);

    // Load node edit: takes belong to the edit they were recorded in,
    // so clear recordedTakes, load the file, bind the resolver.
    void loadNodeEdit (DawdContext& ctx, const juce::File& editFile);

    juce::var stopRecordingCollect (DawdContext& ctx);

    // Put a new action on the current node and save it: the only
    // write path for node actions (acted and take data are derived).
    // coalesce: if the last action on the node is the same (kind, op, params
    // track + name + param), it is replaced instead of appending a new one (e.g.
    // setMidiNotes while drawing). Returns the action id (0 without a tree).
    int recordNodeAction (DawdContext& ctx, const juce::String& kind, const juce::String& op,
                          const juce::var& params = {}, const juce::String& file = {},
                          bool coalesce = false);

    // Auto-section (EngineHelpers autoSection) as its own collect action
    // addSection {name, auto: true} on the node, after the action of the
    // triggering op (decision 2026-10-24); the kind of the
    // node (first action) and the take data stay; undo takes it back with
    // the op. newSection void = no auto-section.
    void recordAutoSection (DawdContext& ctx, const juce::var& newSection);

    // Remove an action from the current node (undoDelete); the reverse of
    // recordNodeAction; false if the node does not (any more) have the action.
    bool removeNodeAction (DawdContext& ctx, int actionId);

    bool isAncestorOf (const TreeState& t, int ancestor, int id);

    // Project change: load the interface mix of the new project (treeOpen,
    // treeSeed, treeClose); syncInterfaceProject loads it after plugging in
    void interfaceProjectChanged (DawdContext& ctx);
    void syncInterfaceProject (DawdContext& ctx);

    // Apply audio settings: at start (buffer), after a project change
    // (rate and bit depth of the song); on quit release PipeWire settings
    void audioStartup (DawdContext& ctx);
    void audioProjectChanged (DawdContext& ctx);
    void audioShutdown (DawdContext& ctx);

    // Temp file with a unique name: several dawd share /tmp (unidaw-7400,
    // suite groups A/B, agents); getNonexistentChildFile gave two processes
    // the same free name, and one then read the render of the other
    // (compare_reference_articulation_flow, 2026-10-29)
    inline juce::File uniqueTempFile (const juce::String& prefix, const juce::String& suffix)
    {
        return juce::File::getSpecialLocation (juce::File::tempDirectory)
                   .getChildFile (prefix + "-" + juce::Uuid().toString() + suffix);
    }
}
