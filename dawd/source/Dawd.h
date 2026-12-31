#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include <optional>
#include <map>
#include <algorithm>
#include <deque>
#include <vector>
#include <array>

#include "TreeState.h"
#include "SampleLibrary.h"
#include "Jobs.h"
#include "Capture.h"
#include "AgentCli.h"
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
    struct GoalHints;   // ops/SongGoal.cpp
    struct TakeCheck;   // ops/TakeRatings.cpp
    class LiveLoudness;
    class LiveScope;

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
    struct AutomationCapture;   // AutomationCapture.cpp

    // An open project that is not the active one (ops/Projects.cpp): edit,
    // song tree and their per-project state stay loaded. Transport, monitor,
    // recording, plugin windows, interface mix and audio rate belong to the
    // active project only. executeOp swaps a slot in for a command with
    // "project" and back afterwards.
    struct ProjectSlot
    {
        std::unique_ptr<te::Edit> edit;
        std::optional<TreeState> tree;
        std::shared_ptr<UndoHistory> undoHistory;
        std::vector<DeletedClip> deletedClips;
        std::vector<std::vector<te::EditItemID>> recordedTakes;
        juce::ValueTree listenState;
        std::map<juce::String, bool> savedMute;
        double playCursor = -1;
    };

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

    // MIDI port that a test instance (midiLoopbackOnly) may open: the ALSA
    // loopback "Midi Through Port-0"
    inline bool isMidiLoopbackPort (const juce::String& name)  { return name.startsWith ("Midi Through"); }

    // MIDI input that a test instance may open: the loopback and the keyboard
    // of its own test (tests/midi2_keyboard.py, name in UNIDAW_TEST_MIDI_IN)
    inline bool isTestMidiInput (const juce::String& name)
    {
        static const auto own = juce::SystemStats::getEnvironmentVariable ("UNIDAW_TEST_MIDI_IN", {});
        return isMidiLoopbackPort (name) || (own.isNotEmpty() && name.startsWith (own));
    }

    struct DawdContext
    {
        // openAudio = false (--no-audio): do not open an audio/MIDI device;
        // offline render and analysis work, playback and recording do not.
        // prefsDir: folder of the engine settings (Settings.xml), the
        // --config directory, so test and measurement instances do not share the settings
        // of the developer instance
        // midiLoopbackOnly (--interface-sim, test suite): only the ALSA
        // "Midi Through" loopback is opened and listed — real MIDI ports
        // (those of the audio interface) stay closed, so no test holds the
        // device's driver
        DawdContext (const juce::String& appName, bool openAudio, const juce::File& prefsDir,
                     bool midiLoopbackOnly = false);

        std::unique_ptr<te::Engine> engine;
        bool midiLoopbackOnly = false;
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
        std::unique_ptr<AgentCli> agent = std::make_unique<AgentCli>();   // agent chat (ops/Agent.cpp)
        // Chat step (turn) of the command that runs now: > 0 while executeOp
        // runs a command of the chat agent (agentChat in the command); its
        // undo steps carry it, its changes land in agentChanges
        int chatTurn = 0;
        // Decisions of the project as the running chat agent got them last
        // ("" = none yet): they go along again only after a change (sendToAgent)
        juce::String agentDecisions;
        juce::CriticalSection agentSendLock;       // agentDecisions, with the send that updates it
        // Open project and version after the last finished command: what
        // agentSendDirect takes, off the message thread (noteForAgentSend)
        juce::CriticalSection agentSettledLock;
        juce::File agentSettledDir;
        int agentSettledVersion = 0;
        std::map<int, juce::Array<juce::var>> agentChanges;   // turn -> changes (agentStatus turns)
        int port = 7400;                           // --port: the agent's MCP server talks to this instance
        juce::File logFile;
        int nextSeq = 1;
        int stateVersion = 0;
        std::vector<ArmedTake> armedTakes;  // armed lanes of the running recording
        double recordFrom = 0;              // song time in s where the running recording started
        const void* loggedTakeEnd = nullptr; // diagnostics: take end already logged without stop
        juce::String pendingTakeSection;    // take section, applies to all lanes
        bool monitorOn = false;
        juce::uint32 lastAudioUse = 0;      // releaseIdleGraph: last played/recorded/monitored/armed
        std::vector<DeletedClip> deletedClips;  // undoDelete, valid in the loaded edit
        std::vector<std::vector<te::EditItemID>> recordedTakes;
        double playEnd = -1;
        double playCursor = -1;             // play cursor of the Flow UI in s (op playCursor), < 0 = none
        std::unique_ptr<PlayStopTimer> playStop;

        // Automation recording (automationRecord, ops/Automation.cpp): mode
        // off | touch | latch | write, a session setting (not in the edit).
        // A pass runs from play to stop: the engine records value changes
        // into the curves, at stop every changed curve becomes a
        // setAutomation action. before = curves of the pass edit at play
        // start per target id and binding (time, value, curve shape), for
        // the undo state and to find the changed targets.
        juce::String autoRecMode = "off";

        // Guided steps (ops/Guides.cpp): the running guide (title, steps)
        // and the index of the current step — session state, not in the
        // project. guideStep == number of steps = finished. guideStatus:
        // how each passed step ended ("done", or "skipped" by guideNext on
        // a step with a done condition) — guideState reports it, so an
        // agent sees what the user did. guideEnded: guideState of the last
        // guide after guideStop (the user closed it).
        juce::var guide;
        int guideStep = 0;
        juce::StringArray guideStatus;
        juce::var guideEnded;
        juce::File uiFile;   // ui/flow.html (--ui)

        struct AutomationPass
        {
            const te::Edit* edit = nullptr;
            std::map<juce::String, std::vector<std::vector<std::array<double, 3>>>> before;
        };
        std::optional<AutomationPass> autoRecPass;
        std::unique_ptr<juce::Timer> autoRecWatch;   // ends the pass when the transport stops by itself
        // What that pass recorded [{param, label, error?}]: no reply carries it, so
        // position does until the next play. autoRecEndSeq numbers these passes
        juce::var autoRecEnded;
        int autoRecEndSeq = 0;

        // Control moves while playing without automation recording, for
        // captureAutomation (AutomationCapture.h); shared_ptr: type is incomplete here
        std::shared_ptr<AutomationCapture> autoCapture;
        std::unique_ptr<AutoSaveTimer> autoSave;
        std::map<juce::String, MeterEntry> meters;   // track ItemID -> client (levels)
        std::vector<std::unique_ptr<te::LevelMeasurer::Client>> retiredMeterClients;
        // Live LUFS at the main output (LiveLoudness.h): owned by the
        // DeviceManager (global output processor), nullptr without a device
        LiveLoudness* loudness = nullptr;
        // Live analyzer of single tracks (LiveAnalyzer.h): track ItemID ->
        // tap on its level meter; detached with clearMeters, gone after idle
        std::map<juce::String, std::shared_ptr<LiveScope>> liveScopes;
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
        // Further open projects (switchProject, treeOpen keepOpen), oldest
        // first; addressDepth > 0 while a command for one of them runs
        // swapped in (no session file, no autosave timer)
        std::vector<ProjectSlot> parked;
        int addressDepth = 0;

        // > 0 while a command that changes the song runs (executeOp). Some
        // wait in a nested message loop (loading a preset, rendering); a
        // command from the API that would change the song then waits in
        // heldCommands, in arrival order (runCommandWhenFree)
        int songOpDepth = 0;
        bool oneUndoStep = false;   // loadTrackPreset or applyRecipe runs its steps: the outer op is the one undo step
        std::deque<std::function<void()>> heldCommands;

        bool audioOpen = false;
        int bufferSetting = 0;
        juce::String chosenInput, chosenOutput;   // audioSettings: chosen device pair, kept while a device is gone
        int mtcFps = 24;   // midiSync: frame rate of the MTC out (24, 25, 30)
        juce::String midiChasePort;   // midiChase: MIDI input whose MTC the transport follows ("" = off)
        std::shared_ptr<juce::Thread> mtcTestSource;   // midiChase {test}: built-in MTC source on Midi Through
        double mtcTestStart = 0, mtcTestSeconds = 0;
        int forcedRate = 0, forcedQuantum = 0;
        double deviceRate = 0; int deviceBuffer = 0;   // ALSA: start values, apply at 0

        // Rating of the takes after a recording (scheduleTakeCheck): the tracks
        // still to rate, a throwaway edit and a worker thread
        std::shared_ptr<TakeCheck> takeCheck;

        // Hints of unidaw in the chat (ops/SongGoal.cpp, startGoalHints):
        // watches the triggers (playback stop, quiet after own changes, a
        // new measure) and runs measureGoal. Last member: it goes first,
        // before the agent, the jobs and the tree it uses.
        std::shared_ptr<GoalHints> goalHints;
    };

    // Take the background (jobs, sound analysis) into the load status;
    // message thread (executeOp, timer)
    void updateBackgroundStatus (DawdContext& ctx);

    void appendEvent (DawdContext& ctx, const juce::String& op, const juce::var& params, const juce::var& result);

    bool isRecording (DawdContext& ctx);

    // Where Play on a controller (Push 2, Mackie Control, OSC) starts, the same
    // as in the Flow UI: the play cursor, else the loop start, else where the
    // transport stands, at the song end 0. Needs an edit (ops/View.cpp)
    double restPosition (DawdContext& ctx);

    // Hints of unidaw in the chat (ops/SongGoal.cpp): starts the watcher of
    // the triggers (once, at the start)
    void startGoalHints (DawdContext& ctx);
    void saveCurrentEdit (DawdContext& ctx);

    // Why an open song cannot be saved and what helps (folder without write
    // access, disk full …), empty if it can. In the replies as `notSaved`
    // (ARCHITECTURE.md, crash protection)
    juce::String notSaved (const TreeState&);

    // Closing would lose changes that cannot be saved: the error text, empty
    // if nothing is lost or the command says discard: true
    juce::String closeLosesChanges (DawdContext& ctx, const juce::var& cmd);

    // Which state of the song is loaded (songVersionOf); a node without a
    // change since older versions of unidaw answers "node-<id>"
    juce::String songVersion (DawdContext& ctx);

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

    // Path of the project file of an edit. Not via te::EditFileOperations:
    // creating one reads and parses the whole file.
    juce::File editFilePath (const te::Edit& edit);

    // Several open projects (ops/Projects.cpp). parkActiveProject: stop,
    // close windows, save, release the graph, move the active project into
    // ctx.parked. activateParked: the slot at index becomes the active
    // project (interface mix and audio rate follow). runInProject: commands
    // with "project" — handled = false if the command is for the active
    // project (or has none) and runs normally.
    void parkActiveProject (DawdContext& ctx);
    // A command for a parked project may wait in a nested message loop
    // (warp files, presets); a command from the API that arrives then waits
    // until the swap is back, or it would land in the parked project
    void callWhenSwappedBack (DawdContext& ctx, std::function<void()> fn);
    // The same for a command that changes the song while another one that
    // changes it runs: it would run in the middle of that one, whose undo
    // step and log entry then come after it (OpRegistry.cpp)
    void runCommandWhenFree (DawdContext& ctx, const juce::String& op, const juce::var& cmd, std::function<void()> fn);
    void activateParked (DawdContext& ctx, int index);

    // agentSend from the API on the thread of its connection: the message
    // reaches the agent also while a long command (render, analyze) holds the
    // message thread (ops/Agent.cpp). afterAgentSend: guide and event log, on
    // the message thread. noteForAgentSend: after every command
    juce::var agentSendDirect (DawdContext& ctx, const juce::var& cmd);
    void afterAgentSend (DawdContext& ctx, const juce::var& cmd, const juce::var& reply);
    void noteForAgentSend (DawdContext& ctx);
    juce::var runInProject (DawdContext& ctx, const juce::String& op, const juce::var& cmd, bool& handled);

    // Plugin scan of new or changed files before listPlugins, on the thread of
    // the HTTP connection instead of the message thread (ops/Processing.cpp)
    void prescanPlugins (DawdContext& ctx);

    // Load node edit: takes belong to the edit they were recorded in,
    // so clear recordedTakes, load the file, bind the resolver.
    // keepListening: solo and listening mute go over to the tracks of the
    // same name in the new edit (branch, checkout, undo, auto-branch,
    // recipe) — not when another project opens.
    void loadNodeEdit (DawdContext& ctx, const juce::File& editFile, bool keepListening = true);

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

    // MTC out (midiSync {mtcFps}): put the frame rate of this computer into
    // the current edit (the engine takes it from there) if it differs —
    // after a load, before the playback graph is built; rebuilds a running one.
    void midiSyncApply (DawdContext& ctx);

    // MTC chase (midiChase): put the setting of this computer into the
    // current edit if it differs there (new edit after branch, checkout,
    // undo, project switch; the input came back) and keep the playback
    // graph — its input instance reads the timecode. Cheap when nothing changed.
    void midiChaseApply (DawdContext& ctx);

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
