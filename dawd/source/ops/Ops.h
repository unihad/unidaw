#pragma once

#include "../Dawd.h"

// All op handlers per family. The registry (OpRegistry.h) knows name,
// family, guards and handler mapping; only the signatures are here.
namespace dawd
{
    // Session: project open/close, directories, daemon life cycle
    juce::var opPing (DawdContext& ctx, const juce::var& cmd);
    juce::var opListOps (DawdContext& ctx, const juce::var& cmd);
    juce::var opAbout (DawdContext& ctx, const juce::var& cmd);
    juce::var opNewEdit (DawdContext& ctx, const juce::var& cmd);
    juce::var opCreateTrack (DawdContext& ctx, const juce::var& cmd);
    juce::var opRenameTrack (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteTrack (DawdContext& ctx, const juce::var& cmd);
    juce::var opListDir (DawdContext& ctx, const juce::var& cmd);
    juce::var opCreateDir (DawdContext& ctx, const juce::var& cmd);
    juce::var opQuit (DawdContext& ctx, const juce::var& cmd);
    juce::var opBatch (DawdContext& ctx, const juce::var& cmd);

    // Test projects: one JSON per feature (test-projects/), built from ops
    juce::var opListTestProjects (DawdContext& ctx, const juce::var& cmd);
    juce::var opOpenTestProject (DawdContext& ctx, const juce::var& cmd);

    // Guided steps (guides/, ops/Guides.cpp): the Flow UI highlights the
    // control of the current step, the step moves on after the op that
    // does it (guideAfterOp in executeOp)
    juce::var opListGuides (DawdContext& ctx, const juce::var& cmd);
    juce::var opGuidePlaces (DawdContext& ctx, const juce::var& cmd);
    juce::var opGuideStart (DawdContext& ctx, const juce::var& cmd);
    juce::var opGuideNext (DawdContext& ctx, const juce::var& cmd);
    juce::var opGuideStop (DawdContext& ctx, const juce::var& cmd);
    juce::var opGuideState (DawdContext& ctx, const juce::var& cmd);
    juce::var opListViews (DawdContext& ctx, const juce::var& cmd);
    juce::var opSearch (DawdContext& ctx, const juce::var& cmd);
    juce::var opGetView (DawdContext& ctx, const juce::var& cmd);
    juce::var opSaveView (DawdContext& ctx, const juce::var& cmd);
    juce::var opRenameView (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteView (DawdContext& ctx, const juce::var& cmd);
    // Own views of a device (ops/DeviceViews.cpp): controls on a grid, per device type in the config folder
    juce::var opListDeviceViews (DawdContext& ctx, const juce::var& cmd);
    juce::var opGetDeviceView (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetDeviceView (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteDeviceView (DawdContext& ctx, const juce::var& cmd);
    // Comments on the Flow UI (ops/UiComments.cpp): per project, address = component id
    juce::var opListUiComments (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetUiComment (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteUiComment (DawdContext& ctx, const juce::var& cmd);
    uint32_t uiCommentSeq();                                  // for position: counts changes
    // Comments to the agent of the chat, todos from them (ops/UiComments.cpp)
    juce::var opSendUiComments (DawdContext& ctx, const juce::var& cmd);
    juce::var opWriteUiTodo (DawdContext& ctx, const juce::var& cmd);
    juce::var opListUiTodos (DawdContext& ctx, const juce::var& cmd);
    juce::var opUpdateUiTodo (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteUiTodo (DawdContext& ctx, const juce::var& cmd);
    juce::var opUiTodoSettings (DawdContext& ctx, const juce::var& cmd);
    // Reference songs of the project (ops/References.cpp): <project>/references.json,
    // no version, no undo; analysis ops resolve {reference} in ops/AnalysisSource.*
    juce::var opListReferences (DawdContext& ctx, const juce::var& cmd);
    juce::var opAddReference (DawdContext& ctx, const juce::var& cmd);
    juce::var opUpdateReference (DawdContext& ctx, const juce::var& cmd);
    juce::var opRemoveReference (DawdContext& ctx, const juce::var& cmd);
    // Marks of a reference or one of its stems (time range + note), in references.json
    juce::var opSetReferenceMark (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteReferenceMark (DawdContext& ctx, const juce::var& cmd);
    // Song goal of the project (ops/SongGoal.cpp): <project>/song-goal.json,
    // summary and points with an optional measure; no version, no undo
    juce::var opSongGoal (DawdContext& ctx, const juce::var& cmd);
    juce::var opGoalMetrics (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetSongGoal (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetGoalPoint (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteGoalPoint (DawdContext& ctx, const juce::var& cmd);
    // Decisions of the project (ops/Decisions.cpp): <project>/decisions.json,
    // what is fixed in this song; no version, no undo
    juce::var opListDecisions (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetDecision (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteDecision (DawdContext& ctx, const juce::var& cmd);
    juce::Array<juce::var> decisionList (DawdContext& ctx);   // for state: [{id, text}]; empty without a tree
    uint32_t decisionSeq();                                   // for position: counts changes
    // What the chat agent has to be told before the next message: the
    // decisions of the open project, "" when it knows them already
    juce::String decisionsForAgent (const juce::File& projectDir, const juce::String& known);

    // Take ratings (ops/TakeRatings.cpp): rate the takes of a track per bar,
    // best take per range, ranges to redo; stored in take-ratings.json
    juce::var opRateTakes (DawdContext& ctx, const juce::var& cmd);
    juce::var opTakeRatings (DawdContext& ctx, const juce::var& cmd);
    // For state: {<track>: {stale}} of the rated tracks of the open project (void without)
    juce::var takeRatingState (DawdContext& ctx);
    // Trigger "take finished" (record stop): for every recorded track that
    // now has two takes or more, the takes are rated after the reply, track by
    // track in the background, and each puts a hint into the agent chat; sets
    // takeCheck [track names] in the reply of record
    void scheduleTakeCheck (DawdContext& ctx, juce::var& recordResult);
    // Hints of unidaw (docs/producer-agent-concept.md, section 6; ops/SongGoal.cpp).
    // goalHintsOn: hints of the open project are on (song-goal.json "hints",
    // default on). deliverHint puts a hint event into the chat; with "Speak
    // up" on it also goes to the agent as a message (agentSend, context
    // "Hint: ..."), within the limits. goalHintsChange: a song change (undo
    // step) — change = chatChange of a user op, void for an op of the agent.
    bool goalHintsOn (DawdContext& ctx);
    void deliverHint (DawdContext& ctx, juce::DynamicObject* ev, const juce::String& ask);
    void goalHintsChange (DawdContext& ctx, const juce::var& change);
    // measureGoal: a job in steps (one point per step) that runs the measure
    // of each point; saveAssessment stores the agent's judgement with the
    // measured metrics of the same version
    juce::var opMeasureGoal (DawdContext& ctx, const juce::var& cmd);
    juce::var opSaveAssessment (DawdContext& ctx, const juce::var& cmd);
    // Mixer snapshots (ops/MixSnapshots.cpp): per project in mix-snapshots.json;
    // recall sets the stored values (one action "Song: Mix", one undo step)
    juce::var opListMixSnapshots (DawdContext& ctx, const juce::var& cmd);
    juce::var opSaveMixSnapshot (DawdContext& ctx, const juce::var& cmd);
    juce::var opRecallMixSnapshot (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteMixSnapshot (DawdContext& ctx, const juce::var& cmd);
    juce::Array<juce::var> mixSnapshotNames (DawdContext& ctx);   // for state; empty without a tree
    juce::var guideView (DawdContext& ctx);   // void = no guide
    bool guideAfterOp (DawdContext& ctx, const juce::String& op, const juce::var& cmd, bool ok);   // true = moved on
    juce::var startGuideFor (DawdContext& ctx, const juce::String& testProject);   // the guide of a test project, void = none

    // Tree: song tree (seed, variants, favorites, status)
    juce::var opTreeState (DawdContext& ctx, const juce::var& cmd);
    juce::var opTreeSeed (DawdContext& ctx, const juce::var& cmd);
    juce::var opTreeOpen (DawdContext& ctx, const juce::var& cmd);
    juce::var opTreeClose (DawdContext& ctx, const juce::var& cmd);

    // Several open projects (Projects.cpp): list, switch the active one
    juce::var opListProjects (DawdContext& ctx, const juce::var& cmd);
    juce::var opFindProjects (DawdContext& ctx, const juce::var& cmd);   // project folders on this computer
    juce::var opSwitchProject (DawdContext& ctx, const juce::var& cmd);
    juce::var opTreeBranch (DawdContext& ctx, const juce::var& cmd);
    juce::var opTreeCheckout (DawdContext& ctx, const juce::var& cmd);
    juce::var opTreeReset (DawdContext& ctx, const juce::var& cmd);
    juce::var opTreeDelete (DawdContext& ctx, const juce::var& cmd);
    // The current node was created by auto-branch, has no action, is no
    // favorite and has no children: delete it, back to the parent node,
    // drop it from the undo history. Returns its id, 0 = nothing removed.
    int removeEmptyAutoNode (DawdContext& ctx);
    juce::var opTreeTerminateFavorite (DawdContext& ctx, const juce::var& cmd);
    juce::var opTreeLabel (DawdContext& ctx, const juce::var& cmd);
    juce::var opBounceNode (DawdContext& ctx, const juce::var& cmd);
    juce::var opTreeNote (DawdContext& ctx, const juce::var& cmd);
    juce::var opTreeSettings (DawdContext& ctx, const juce::var& cmd);
    juce::var opUndo (DawdContext& ctx, const juce::var& cmd);
    juce::var opRedo (DawdContext& ctx, const juce::var& cmd);

    // Compact: throw out non-favorite material globally (dry run + run)
    juce::var opTreeCompactPreview (DawdContext& ctx, const juce::var& cmd);
    juce::var opTreeCompact (DawdContext& ctx, const juce::var& cmd);

    // Section: song structure
    juce::var opAddSection (DawdContext& ctx, const juce::var& cmd);
    juce::var opUpdateSection (DawdContext& ctx, const juce::var& cmd);
    juce::var opMoveSection (DawdContext& ctx, const juce::var& cmd);
    juce::var opAddMarker (DawdContext& ctx, const juce::var& cmd);      // markers: named points in time
    juce::var opUpdateMarker (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteMarker (DawdContext& ctx, const juce::var& cmd);
    juce::var opAddSongMark (DawdContext& ctx, const juce::var& cmd);    // song marks: range + tracks + note
    juce::var opUpdateSongMark (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteSongMark (DawdContext& ctx, const juce::var& cmd);
    juce::var opAddSubsection (DawdContext& ctx, const juce::var& cmd);   // subsections: named ranges in a section, up to 3 levels
    juce::var opUpdateSubsection (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteSubsection (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetVideo (DawdContext& ctx, const juce::var& cmd);       // video in the timeline (ops/Video.cpp)
    juce::var opAddVideoAudio (DawdContext& ctx, const juce::var& cmd);
    juce::var videoState (te::Edit&);                                     // state.video, void without video
    juce::ValueTree videoCopy (te::Edit&);                                // bounceNode: the video of the source …
    void putVideo (te::Edit&, juce::ValueTree, double shift);            // … into the new node, offset shifted

    // Media: audio and MIDI (record, insert, monitor, take, clip edit)
    juce::var opRecord (DawdContext& ctx, const juce::var& cmd);
    juce::var opArmTrack (DawdContext& ctx, const juce::var& cmd);
    juce::var opMonitor (DawdContext& ctx, const juce::var& cmd);
    juce::var opInputGain (DawdContext& ctx, const juce::var& cmd);
    juce::var opInputLevel (DawdContext& ctx, const juce::var& cmd);
    juce::var opListInputs (DawdContext& ctx, const juce::var& cmd);
    juce::var opAssignInput (DawdContext& ctx, const juce::var& cmd);
    juce::var opClearInput (DawdContext& ctx, const juce::var& cmd);
    juce::var opAddClip (DawdContext& ctx, const juce::var& cmd);
    juce::var opAddMidiClip (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteClip (DawdContext& ctx, const juce::var& cmd);
    juce::var opUndoDelete (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetMidiNotes (DawdContext& ctx, const juce::var& cmd);
    juce::var opEditNotes (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetControllers (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetControllerNames (DawdContext& ctx, const juce::var& cmd);
    juce::var opExportMidi (DawdContext& ctx, const juce::var& cmd);
    juce::var opQuantizeClip (DawdContext& ctx, const juce::var& cmd);
    juce::var opTrimClip (DawdContext& ctx, const juce::var& cmd);
    juce::var opMoveClip (DawdContext& ctx, const juce::var& cmd);
    juce::var opLastTake (DawdContext& ctx, const juce::var& cmd);

    // Select: favorites on material (clips and sections)
    juce::var opFavoriteClip (DawdContext& ctx, const juce::var& cmd);
    juce::var opFavoriteSection (DawdContext& ctx, const juce::var& cmd);

    // Processing: plugin modules, routing matrix, parameters, render/analysis
    juce::var opRender (DawdContext& ctx, const juce::var& cmd);
    juce::var opRenderNode (DawdContext& ctx, const juce::var& cmd);
    juce::var opPeak (DawdContext& ctx, const juce::var& cmd);
    juce::var opClipPeaks (DawdContext& ctx, const juce::var& cmd);
    juce::var opClipSpectrogram (DawdContext& ctx, const juce::var& cmd);
    juce::var opClipSpectrum (DawdContext& ctx, const juce::var& cmd);
    juce::var opDump (DawdContext& ctx, const juce::var& cmd);
    juce::var opListPlugins (DawdContext& ctx, const juce::var& cmd);
    juce::var opAddPlugin (DawdContext& ctx, const juce::var& cmd);
    juce::var opRemovePlugin (DawdContext& ctx, const juce::var& cmd);
    juce::var opLinkPlugin (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetChain (DawdContext& ctx, const juce::var& cmd);
    juce::var opConnect (DawdContext& ctx, const juce::var& cmd);
    juce::var opDisconnect (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetEdge (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetWet (DawdContext& ctx, const juce::var& cmd);
    juce::var opRouting (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetParameter (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetModulation (DawdContext& ctx, const juce::var& cmd);   // mod matrix of an instrument
    juce::var opSetCable (DawdContext& ctx, const juce::var& cmd);        // cables inside a modular instrument
    juce::var opRenderStems (DawdContext& ctx, const juce::var& cmd);
    juce::var opRenderBatch (DawdContext& ctx, const juce::var& cmd);
    juce::var opPickInstrument (DawdContext& ctx, const juce::var& cmd);
    juce::var opAddLayer (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetLayer (DawdContext& ctx, const juce::var& cmd);
    juce::var opRemoveLayer (DawdContext& ctx, const juce::var& cmd);

    // New unwired module with an instrument (plugin name, format, uid like
    // addPlugin): {ok, id, name, format, uid} or {ok: false, error}, then
    // nothing changed
    juce::var addInstrumentModule (DawdContext& ctx, const juce::String& name, const juce::String& format, const juce::String& uid);

    // Instrument module for a MIDI track (createTrack instrument,
    // pickInstrument): resolve the plugin, track -> instrument -> Main. No
    // node action (the callers book collect). Error: {ok false, error}.
    juce::var addInstrumentToTrack (DawdContext& ctx, int trackIndex, const juce::var& cmd);
    juce::var opAnalyze (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetSamples (DawdContext& ctx, const juce::var& cmd);
    juce::File sampleFileFor (DawdContext& ctx, const juce::String& path, juce::String& err);
    juce::var opSliceSample (DawdContext& ctx, const juce::var& cmd);
    juce::var opSplitClip (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetClip (DawdContext& ctx, const juce::var& cmd);
    juce::var opStretchClip (DawdContext& ctx, const juce::var& cmd);
    juce::var opWarpClip (DawdContext& ctx, const juce::var& cmd);
    juce::var opLoopClip (DawdContext& ctx, const juce::var& cmd);
    juce::var opDuplicateClip (DawdContext& ctx, const juce::var& cmd);
    juce::var opDuplicateSection (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteSection (DawdContext& ctx, const juce::var& cmd);
    juce::var opSampleLibraries (DawdContext& ctx, const juce::var& cmd);
    juce::var opFindSamples (DawdContext& ctx, const juce::var& cmd);
    juce::var opListSamples (DawdContext& ctx, const juce::var& cmd);
    juce::var opCompareReference (DawdContext& ctx, const juce::var& cmd);

    // References from the system audio (ops/Capture.cpp): capture,
    // song boundaries, store songs as WAV
    juce::var opCapture (DawdContext& ctx, const juce::var& cmd);
    juce::var opCaptureStatus (DawdContext& ctx, const juce::var& cmd);
    juce::var opDetectSongBoundaries (DawdContext& ctx, const juce::var& cmd);
    juce::var opSaveCaptureSongs (DawdContext& ctx, const juce::var& cmd);

    // Agent chat (ops/Agent.cpp): local agent CLI with the unidaw MCP server
    juce::var opAgentStatus (DawdContext& ctx, const juce::var& cmd);
    juce::var opAgentStart (DawdContext& ctx, const juce::var& cmd);
    juce::var opAgentSend (DawdContext& ctx, const juce::var& cmd);
    // One message to the running chat agent, with the project's decisions
    // in front when it does not know them yet (agentSend, sendUiComments)
    AgentCli::Sent sendToAgent (DawdContext& ctx, const juce::String& text, const juce::String& context);
    juce::var opAgentStop (DawdContext& ctx, const juce::var& cmd);
    juce::var opAgentDismissHint (DawdContext& ctx, const juce::var& cmd);
    juce::var opAgentUndo (DawdContext& ctx, const juce::var& cmd);

    // Render a mix range (song, section, start/end; track = only this track with
    // its lanes like a stem) as 32-bit float WAV to dest — for the
    // analysis ops. Up to 2 s before start run along as pre-roll (reverb,
    // settling; back to the start of a MIDI note sounding at start, at most
    // 30 s), the file contains only the range. Returns range and
    // checked track index (-1 = all). Error text or "".
    juce::String renderMixRange (DawdContext& ctx, const juce::var& cmd, const juce::File& dest,
                                 double& start, double& end, int& trackIndex);

    // The same render in steps (a long analysis of the own song): open()
    // checks the command and sets start, end and track without rendering;
    // step (ms) then renders at most about that long, false = finished (error
    // says how). Between two steps other commands may run, so edit is then a
    // copy (copyEditForRender).
    struct MixRender
    {
        MixRender (DawdContext&, te::Edit&, juce::File dest);
        ~MixRender();

        juce::String open (const juce::var& cmd);
        bool step (double ms);

        double start = 0.0, end = 0.0, progress = 0.0;
        int track = -1;
        juce::String error;
        te::Edit& edit;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl;
    };

    // The open edit as it is now, loaded once more only for rendering; solo and
    // listening mute are not in it. nullptr if there is no edit file.
    std::unique_ptr<te::Edit> copyEditForRender (DawdContext& ctx);

    // Render with ready renderer parameters (like render: plugins
    // settle, listening aids off). Error text or "".
    juce::String renderWithParams (DawdContext& ctx, te::Renderer::Parameters& r);

    // Render of a throwaway edit (r.edit) that leaves the message thread free:
    // start and finish on the message thread, run on a worker thread in
    // between (it ends early when the thread should exit). Only the graph is
    // built on the message thread; blocks, and the half second the engine
    // waits before them, run on the worker. The edit outlives the object.
    // Never the open edit: a command in between could change it.
    class DetachedRender
    {
    public:
        DetachedRender (DawdContext& ctx, const te::Renderer::Parameters& r);
        ~DetachedRender();

        juce::String start();                 // error text or ""
        void run();
        bool finish (juce::String& error);    // false: audio was read too late, start again
    private:
        struct State;
        std::unique_ptr<State> state;
    };

    // Load the edit of another node only for rendering (routing, tempos,
    // file paths relative to the edit file) — the open project stays as it
    // is (renderNode, bounceNode, renderBatch). nullptr if it does not load.
    std::unique_ptr<te::Edit> loadEditForRender (DawdContext& ctx, const juce::File& editFile);

    // Mix of an edit with the render options of render (format, rate,
    // bit depth, section/start/end, tail, normalize, force …) to dest, always
    // stereo. Result like render (file, bytes, …, clippedSamples) or
    // {ok: false, error}.
    juce::var renderEditMix (DawdContext& ctx, te::Edit& edit, const juce::var& opts, const juce::File& dest);

    // Stems of an edit like renderStems (cmd: render options, master,
    // groups) into dir — result like renderStems
    juce::var renderStemsOf (DawdContext& ctx, te::Edit& edit, const juce::var& cmd, const juce::File& dir);

    // Rate for internal renders (freeze, bounce): the device's if it
    // is a render rate, otherwise 44.1 kHz
    double freezeSampleRate (DawdContext& ctx);

    // Freeze/flatten (family processing, ops/Freeze.cpp). frozenTrackError:
    // message if the track is frozen (executeOp uses it to block ops on
    // its material and its chain), otherwise "".
    juce::var opFreezeTrack (DawdContext& ctx, const juce::var& cmd);
    juce::var opFlattenTrack (DawdContext& ctx, const juce::var& cmd);
    juce::String frozenTrackError (DawdContext& ctx, int trackIndex);

    // Clip FX (family processing, ops/ClipFx.cpp): processClip renders an
    // audio clip offline through modules; child DAWDFX on the clip holds the
    // original. clipFxOf: field for state (void without processing)
    juce::var opProcessClip (DawdContext& ctx, const juce::var& cmd);
    extern const juce::Identifier fxTreeId;
    bool isClipProcessed (const te::AudioClipBase&);
    juce::var clipFxOf (const te::AudioClipBase&);

    // Pitch correction in audio (family processing, ops/PitchCorrection.cpp,
    // PitchCorrection.h): analyzePitch {track, name} | {file} reads the notes
    // and the pitch curve; correctPitch {track, name, notes, shift?, snap?,
    // flatten?, scale?, reset?} | {track, name, clear: true} renders the clip
    // with the edits; child DAWDPITCH on the clip holds them and the source.
    // clipPitchOf: field for state (void without correction)
    juce::var opAnalyzePitch (DawdContext& ctx, const juce::var& cmd);
    juce::var opCorrectPitch (DawdContext& ctx, const juce::var& cmd);
    extern const juce::Identifier pitchTreeId;
    bool isPitchCorrected (const te::AudioClipBase&);
    juce::var clipPitchOf (const te::AudioClipBase&);

    // Repair of an audio clip from its surroundings (family processing,
    // ops/Repair.cpp, AudioRepair.h): findClicks {track, name | file,
    // sensitivity?} reads the clicks and repaired regions, repairClip {track,
    // name, clicks | start, end, fLow?, fHigh? | remove | clear} renders the
    // clip with the repairs; child DAWDREPAIR on the clip holds them and the
    // source. clipRepairOf: field for state (void without repairs)
    juce::var opFindClicks (DawdContext& ctx, const juce::var& cmd);
    juce::var opRepairClip (DawdContext& ctx, const juce::var& cmd);
    extern const juce::Identifier repairTreeId;
    bool isRepaired (const te::AudioClipBase&);
    juce::var clipRepairOf (const te::AudioClipBase&);

    // ARA 2 editor at an audio clip (ops/Ara.cpp, Ara.h)
    juce::var opSetClipAra (DawdContext& ctx, const juce::var& cmd);
    // Every scanned third-party plugin (ops/Processing.cpp, like listPlugins)
    std::vector<juce::PluginDescription> scannedPlugins (DawdContext& ctx);

    // Live chain per clip (ops/ClipFx.cpp, ClipChain.h): addClipPlugin
    // {track, name, plugin, format?, uid?, label?, index?} puts an audio effect
    // at the clip ("c<N>"), removeClipPlugin {plugin} takes it away
    juce::var opAddClipPlugin (DawdContext& ctx, const juce::var& cmd);
    juce::var opRemoveClipPlugin (DawdContext& ctx, const juce::var& cmd);

    // Groups/submix (family processing or view, ops/Groups.cpp): a
    // group bus in the routing matrix. groupInfo/groupList: fields for
    // state (timeline, mixer), groupOfTrack: innermost group of a track ("")
    juce::var opCreateGroup (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetGroup (DawdContext& ctx, const juce::var& cmd);
    juce::var opRemoveGroup (DawdContext& ctx, const juce::var& cmd);
    juce::var opGroupMix (DawdContext& ctx, const juce::var& cmd);
    juce::var groupInfo (te::Edit& edit, const juce::String& id);
    juce::Array<juce::var> groupList (te::Edit& edit);
    juce::String groupOfTrack (te::Edit& edit, int track);

    // Music analysis (family processing, ops/Analysis.cpp)
    juce::var opDetectTempo (DawdContext& ctx, const juce::var& cmd);
    juce::var opExtractGroove (DawdContext& ctx, const juce::var& cmd);
    juce::var opDetectKey (DawdContext& ctx, const juce::var& cmd);
    juce::var opRenamePlugin (DawdContext& ctx, const juce::var& cmd);
    juce::var opPluginWindow (DawdContext& ctx, const juce::var& cmd);
    juce::var opPluginWindowSim (DawdContext& ctx, const juce::var& cmd);
    juce::var opReloadPlugin (DawdContext& ctx, const juce::var& cmd);
    juce::var opPluginHosting (DawdContext& ctx, const juce::var& cmd);
    juce::var opDescribeVoice (DawdContext& ctx, const juce::var& cmd);
    juce::var opDescribeTimbre (DawdContext& ctx, const juce::var& cmd);
    juce::var opCompareVoice (DawdContext& ctx, const juce::var& cmd);
    juce::var opCompareStems (DawdContext& ctx, const juce::var& cmd);
    juce::var opDescribeDrums (DawdContext& ctx, const juce::var& cmd);
    juce::var opCompareDrums (DawdContext& ctx, const juce::var& cmd);
    juce::var opAnalyzeStructure (DawdContext& ctx, const juce::var& cmd);
    juce::var opAnalyzeHarmony (DawdContext& ctx, const juce::var& cmd);
    juce::var opFindRepeats (DawdContext& ctx, const juce::var& cmd);
    juce::var opAudioToMidi (DawdContext& ctx, const juce::var& cmd);
    juce::var opSeparateStems (DawdContext& ctx, const juce::var& cmd);
    juce::var opCompareClasses (DawdContext& ctx, const juce::var& cmd);
    juce::var opDescribeLayers (DawdContext& ctx, const juce::var& cmd);

    // Played chords instead of note detection (audioToMidi/addMidiFromAudio
    // {shape: "chords"}, ops/Voice.cpp): hits on the 16th grid
    // (visible onsets and hidden re-attacks), per hit the
    // sounding pitch classes in the core register with small voice movement, length
    // up to the next hit or the pause, velocity by attack strength,
    // strum as measured. Times in seconds from source start; info: overview.
    struct PlayedNote { int pitch = 60; double start = 0.0, length = 0.0; int velocity = 100; };
    juce::String playedChords (DawdContext& ctx, const juce::var& cmd, std::vector<PlayedNote>& out, juce::var& info);
    // As a read-only analysis (runAnalysis): reply makes the result from the notes
    juce::var analysePlayedChords (DawdContext& ctx, const juce::String& kind, const juce::var& cmd,
                                   std::function<juce::var (const std::vector<PlayedNote>&, const juce::var& info)> reply);
    juce::var opSplitLayer (DawdContext& ctx, const juce::var& cmd);
    juce::var opCompareSeparated (DawdContext& ctx, const juce::var& cmd);

    // Folder of the four stems of a whole file (separateStems {file} without range)
    juce::File wholeFileStemsDir (DawdContext& ctx, const juce::File& file);
    // Six stems of a file as analysis material (ops/Stems.cpp): file, start?,
    // end? like separateStems, at most 60 s, folder under <config>/stems/. If they
    // are missing, they are separated now with the 53-class model — blocking,
    // minutes: only from a job. A silent stem has no file. progress (0..1)
    // returns false = abort. Error text or "".
    juce::String fileStemsNow (DawdContext& ctx, const juce::var& cmd, juce::File& dir, bool& cached,
                               const std::function<bool (double)>& progress);
    // The reasons known before the job: model, file, range. "" = can run
    juce::String fileStemsError (DawdContext& ctx, const juce::var& cmd);
    juce::var opJobStatus (DawdContext& ctx, const juce::var& cmd);
    // State of a job as answer (job, kind, status, progress, seconds, result)
    juce::var jobVar (Job& j);
    // Job in steps on the message thread (Jobs.h); its state as answer
    juce::var startSteppedJob (DawdContext& ctx, const juce::String& kind, std::shared_ptr<SteppedWork> work);
    juce::var opAddMidiFromAudio (DawdContext& ctx, const juce::var& cmd);

    // Automation (family processing, ops/Automation.cpp)
    juce::var opListAutomatable (DawdContext& ctx, const juce::var& cmd);
    juce::var opAutomation (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetAutomation (DawdContext& ctx, const juce::var& cmd);
    juce::var opClearAutomation (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetModifier (DawdContext& ctx, const juce::var& cmd);
    juce::var opClearModifier (DawdContext& ctx, const juce::var& cmd);
    juce::var opAutomationRecord (DawdContext& ctx, const juce::var& cmd);
    juce::var opCaptureAutomation (DawdContext& ctx, const juce::var& cmd);

    // Automation recording pass (play to stop): start at play (only if
    // armed), finish at stop — books every changed curve as setAutomation,
    // returns [{param, points, error?}]. held: the pass goes on in the edit of
    // an auto-branch, with the values the one before had (automationHeld)
    using HeldValues = std::map<juce::String, std::vector<float>>;   // target id -> value per binding
    HeldValues automationHeld (te::Edit& edit);
    void startAutomationPass (DawdContext& ctx, const HeldValues& held = {});
    juce::var finishAutomationPass (DawdContext& ctx);

    // Around a control op while write is armed and the song is stopped: an
    // automated control that it sets stays there instead of following its curve,
    // so the next pass starts with the value that is shown
    struct WriteStartScope
    {
        WriteStartScope (DawdContext& ctx, bool controlMove);
        ~WriteStartScope();

        struct Hold;
        std::unique_ptr<Hold> hold;
    };
    juce::var opListParameters (DawdContext& ctx, const juce::var& cmd);
    juce::var opPluginInfo (DawdContext& ctx, const juce::var& cmd);

    // Sound vectors (CLAP) for search and catalogs (ops/Library.cpp):
    // soundQuery builds the query vector from text (German sound words are
    // translated) or like (reference as in findSamples); embedSoundFile
    // sets clap (clap::encode) and sound (features) for analyze {file, embed}
    juce::String soundQuery (DawdContext& ctx, const juce::String& text, const juce::var& like, std::vector<float>& qvec,
                             juce::var& reference, juce::String* english = nullptr);
    juce::String embedSoundFile (DawdContext& ctx, const juce::File& file, double start, double end, juce::DynamicObject& out);

    // Presets (family processing, ops/Presets.cpp)
    juce::var opListPresets (DawdContext& ctx, const juce::var& cmd);
    juce::var opLoadPreset (DawdContext& ctx, const juce::var& cmd);
    juce::var opSavePreset (DawdContext& ctx, const juce::var& cmd);
    juce::var opFindPresets (DawdContext& ctx, const juce::var& cmd);

    // Classes of the preset catalogs that name a role ("synth" = no role
    // known). classOfPresetName: by the words in category and name, like the
    // catalogs, or "". classByNeighbours: class of a sound from the presets
    // closest to its CLAP vector (of the catalog phrase); "" = not clear,
    // heard names the classes nearby
    const juce::StringArray& presetRoles();
    juce::String classOfPresetName (const juce::String& category, const juce::String& name);
    juce::String classByNeighbours (const std::vector<float>& vec, juce::StringArray& heard);

    // Sound matching (family processing, ops/SoundMatch.cpp): matchSound
    // searches presets for a reference sound, tuneSound moves parameters of a
    // module toward the reference — both as a job (jobStatus)
    juce::var opMatchSound (DawdContext& ctx, const juce::var& cmd);
    juce::var opTuneSound (DawdContext& ctx, const juce::var& cmd);

    // Preview of a plugin in a throwaway edit (ops/PluginPreview.cpp)
    juce::var opPreviewPlugin (DawdContext& ctx, const juce::var& cmd);

    // State of a new plugin as addPlugin resolves it (built-in or
    // scanned, name + format?/uid?) — invalid with error; cls gets its
    // class (instrument, midiFx, audioFx)
    juce::ValueTree newPluginState (DawdContext& ctx, const juce::String& name, const juce::String& format,
                                    const juce::String& uid, juce::String& error, juce::String* cls = nullptr);

    // Loads a preset ({path, program?} | {program} | {name} | {sound}, as
    // loadPreset takes it) into any instance of its plugin, also one that is
    // not in the song (previewPlugin, a new instrument); error text or ""
    juce::String applyPreset (DawdContext& ctx, te::Plugin& plugin, const juce::var& preset);

    // Scanned plugins as pluginKey (format, name)
    juce::String pluginKey (const juce::String& format, const juce::String& name);
    std::set<juce::String> installedPluginKeys (DawdContext& ctx);

    // The plugin scan still runs (after the start, or a slow file in the
    // background): a plugin missing in installedPluginKeys may be installed.
    // Ask after installedPluginKeys, on the message thread
    bool pluginScanRunning();

    // Measurement of a parameter from the plugin profile (measured.parameters), sameAs
    // resolved and needs rewritten to the own number (like pluginInfo)
    juce::var profileMeasurement (const juce::var& measured, const juce::String& name);
    juce::var opSetPluginFile (DawdContext& ctx, const juce::var& cmd);

    // Recipe catalog (family recipes, ops/Recipes.cpp)
    juce::var opSaveRecipe (DawdContext& ctx, const juce::var& cmd);
    juce::var opRecipeInfo (DawdContext& ctx, const juce::var& cmd);
    juce::var opFindRecipes (DawdContext& ctx, const juce::var& cmd);
    juce::var opApplyRecipe (DawdContext& ctx, const juce::var& cmd);
    juce::var opRateRecipe (DawdContext& ctx, const juce::var& cmd);

    // Track presets (ops/TrackPresets.cpp): a whole track under a name, for every project
    juce::var opSaveTrackPreset (DawdContext& ctx, const juce::var& cmd);
    juce::var opListTrackPresets (DawdContext& ctx, const juce::var& cmd);
    juce::var opLoadTrackPreset (DawdContext& ctx, const juce::var& cmd);
    juce::var opDeleteTrackPreset (DawdContext& ctx, const juce::var& cmd);

    // Recipes whose modules contain this plugin (format + uid as in pluginInfo),
    // without discarded ones: [{id, title, kind, status, stars}]
    juce::var recipesWithPlugin (DawdContext& ctx, const juce::String& format, const juce::String& uid, int limit);

    // View: state, transport, mix
    juce::var opState (DawdContext& ctx, const juce::var& cmd);
    juce::var opPlay (DawdContext& ctx, const juce::var& cmd);
    juce::var opPlayCursor (DawdContext& ctx, const juce::var& cmd);
    juce::var opLoop (DawdContext& ctx, const juce::var& cmd);
    juce::var opPosition (DawdContext& ctx, const juce::var& cmd);
    juce::var opTrackMix (DawdContext& ctx, const juce::var& cmd);
    juce::var opMainMix (DawdContext& ctx, const juce::var& cmd);
    juce::var opLevels (DawdContext& ctx, const juce::var& cmd);
    juce::var opLiveAnalyzer (DawdContext& ctx, const juce::var& cmd);
    juce::var opLaneActive (DawdContext& ctx, const juce::var& cmd);

    // Comping (ops/Comp.cpp): per time range one lane plays
    juce::var opCompLane (DawdContext& ctx, const juce::var& cmd);

    // Interface: hardware monitoring of the audio interface (Fireface UC)
    juce::var opInterfaceState (DawdContext& ctx, const juce::var& cmd);
    juce::var opSetInterface (DawdContext& ctx, const juce::var& cmd);
    juce::var opInterfaceMeters (DawdContext& ctx, const juce::var& cmd);

    // Audio: rate/bit depth of the song, buffer size of the device
    juce::var opAudioSettings (DawdContext& ctx, const juce::var& cmd);
    juce::var opInterfaceSim (DawdContext& ctx, const juce::var& cmd);
    // MIDI sync out: MTC and MIDI Clock at one MIDI output
    juce::var opMidiSync (DawdContext& ctx, const juce::var& cmd);
    // MTC chase: the transport follows incoming MIDI Timecode at one MIDI input
    juce::var opMidiChase (DawdContext& ctx, const juce::var& cmd);

    // Ableton Link: tempo, bar and start/stop with other apps on the network (Link.h)
    juce::var opAbletonLink (DawdContext& ctx, const juce::var& cmd);

    // OSC remote control: receiving on/off, port, address (Osc.h)
    juce::var opOscSettings (DawdContext& ctx, const juce::var& cmd);
    juce::var opPush2 (DawdContext& ctx, const juce::var& cmd);
    juce::var opMidiLearn (DawdContext& ctx, const juce::var& cmd);
    juce::var opMackie (DawdContext& ctx, const juce::var& cmd);
}
