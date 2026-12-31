#include "OpRegistry.h"
#include "ExternalMidi.h"
#include "PluginSandbox.h"

#include "ops/Ops.h"
#include "AutomationCapture.h"
#include "Undo.h"
#include "PluginWindows.h"
#include "Routing.h"
#include "Sidechain.h"
#include "EngineHelpers.h"
#include "EditLimits.h"
#include "Ara.h"
#include "ClipChain.h"
#include "ClipLevel.h"
#include "InstrumentLayers.h"
#include "Link.h"
#include "RecordedExpression.h"
#include "ops/AnalysisSource.h"

#include <map>

namespace dawd
{
    const std::vector<OpDef>& opTable()
    {
        static const std::vector<OpDef> table = {
            //     name                  kind           mutating  edit   tree   tree+edit  tree|edit  blockRec  handler
            { "ping",                "session",     false, false, false, false, false, false, opPing },
            { "listOps",             "session",     false, false, false, false, false, false, opListOps },
            { "about",               "session",     false, false, false, false, false, false, opAbout },
            { "batch",               "session",     false, false, false, false, false, false, opBatch },
            { "newEdit",             "session",      true, false, false, false, false,  true, opNewEdit },
            { "createTrack",         "session",      true,  true, false, false, false, false, opCreateTrack },
            { "renameTrack",         "session",      true,  true, false, false, false, false, opRenameTrack },
            { "deleteTrack",         "session",      true,  true, false, false, false,  true, opDeleteTrack },
            { "listDir",             "session",     false, false, false, false, false, false, opListDir },
            { "createDir",           "session",      true, false, false, false, false, false, opCreateDir },
            { "quit",                "session",      true, false, false, false, false, false, opQuit },
            { "listTestProjects",    "session",     false, false, false, false, false, false, opListTestProjects },
            { "openTestProject",     "session",      true, false, false, false, false,  true, opOpenTestProject },
            { "listGuides",          "session",     false, false, false, false, false, false, opListGuides },
            { "guidePlaces",         "session",     false, false, false, false, false, false, opGuidePlaces },
            { "guideStart",          "session",     false, false, false, false, false, false, opGuideStart },
            { "guideNext",           "session",     false, false, false, false, false, false, opGuideNext },
            { "guideStop",           "session",     false, false, false, false, false, false, opGuideStop },
            { "guideState",          "session",     false, false, false, false, false, false, opGuideState },
            { "listViews",           "session",     false, false, false, false, false, false, opListViews },
            { "search",              "session",     false, false, false, false, false, false, opSearch },
            { "getView",             "session",     false, false, false, false, false, false, opGetView },
            { "saveView",            "session",     false, false, false, false, false, false, opSaveView },
            { "renameView",          "session",     false, false, false, false, false, false, opRenameView },
            { "deleteView",          "session",     false, false, false, false, false, false, opDeleteView },
            { "listDeviceViews",     "session",     false, false, false, false, false, false, opListDeviceViews },
            { "getDeviceView",       "session",     false,  true, false, false, false, false, opGetDeviceView },
            { "setDeviceView",       "session",     false,  true, false, false, false, false, opSetDeviceView },
            { "deleteDeviceView",    "session",     false,  true, false, false, false, false, opDeleteDeviceView },
            { "listUiComments",      "session",     false, false,  true, false, false, false, opListUiComments },
            { "setUiComment",        "session",     false, false,  true, false, false, false, opSetUiComment },
            { "deleteUiComment",     "session",     false, false,  true, false, false, false, opDeleteUiComment },
            { "sendUiComments",      "session",     false, false,  true, false, false, false, opSendUiComments },
            { "writeUiTodo",         "session",     false, false,  true, false, false, false, opWriteUiTodo },
            { "listUiTodos",         "session",     false, false,  true, false, false, false, opListUiTodos },
            { "updateUiTodo",        "session",     false, false,  true, false, false, false, opUpdateUiTodo },
            { "deleteUiTodo",        "session",     false, false,  true, false, false, false, opDeleteUiTodo },
            { "listReferences",      "session",     false, false,  true, false, false, false, opListReferences },
            { "addReference",        "session",     false, false,  true, false, false, false, opAddReference },
            { "updateReference",     "session",     false, false,  true, false, false, false, opUpdateReference },
            { "removeReference",     "session",     false, false,  true, false, false, false, opRemoveReference },
            { "setReferenceMark",    "session",     false, false,  true, false, false, false, opSetReferenceMark },
            { "deleteReferenceMark", "session",     false, false,  true, false, false, false, opDeleteReferenceMark },
            { "songGoal",            "session",     false, false,  true, false, false, false, opSongGoal },
            { "goalMetrics",         "session",     false, false, false, false, false, false, opGoalMetrics },
            { "setSongGoal",         "session",     false, false,  true, false, false, false, opSetSongGoal },
            { "setGoalPoint",        "session",     false, false,  true, false, false, false, opSetGoalPoint },
            { "deleteGoalPoint",     "session",     false, false,  true, false, false, false, opDeleteGoalPoint },
            { "listDecisions",       "session",     false, false,  true, false, false, false, opListDecisions },
            { "setDecision",         "session",     false, false,  true, false, false, false, opSetDecision },
            { "deleteDecision",      "session",     false, false,  true, false, false, false, opDeleteDecision },
            { "rateTakes",           "processing",  false, false, false,  true, false,  true, opRateTakes },
            { "takeRatings",         "processing",  false, false, false,  true, false, false, opTakeRatings },
            { "measureGoal",         "session",     false, false,  true, false, false, false, opMeasureGoal },
            { "saveAssessment",      "session",     false, false,  true, false, false, false, opSaveAssessment },
            { "uiTodoSettings",      "session",     false, false, false, false, false, false, opUiTodoSettings },

            { "treeState",           "tree",        false, false,  true, false, false, false, opTreeState },
            { "treeSeed",            "tree",         true, false, false, false, false, false, opTreeSeed },
            { "treeOpen",            "tree",         true, false, false, false, false, false, opTreeOpen },
            { "treeClose",           "tree",         true, false, false, false,  true,  true, opTreeClose },
            { "listProjects",        "tree",        false, false, false, false, false, false, opListProjects },
            { "findProjects",        "tree",        false, false, false, false, false, false, opFindProjects },
            { "switchProject",       "tree",         true, false,  true, false, false,  true, opSwitchProject },
            { "treeBranch",          "tree",         true, false, false,  true, false,  true, opTreeBranch },
            { "bounceNode",          "tree",         true, false, false,  true, false,  true, opBounceNode },
            { "treeCheckout",        "tree",         true, false, false,  true, false,  true, opTreeCheckout },
            { "treeReset",           "tree",         true, false, false,  true, false,  true, opTreeReset },
            { "treeDelete",          "tree",         true, false, false,  true, false,  true, opTreeDelete },
            { "treeTerminate",       "tree",         true, false,  true, false, false, false, opTreeTerminateFavorite },
            { "treeFavorite",        "tree",         true, false,  true, false, false, false, opTreeTerminateFavorite },
            { "treeLabel",           "tree",         true, false,  true, false, false, false, opTreeLabel },
            { "treeNote",            "tree",         true, false,  true, false, false, false, opTreeNote },
            { "treeSettings",        "tree",         true, false,  true, false, false, false, opTreeSettings },
            { "undo",                "tree",         true, false, false,  true, false,  true, opUndo },
            { "redo",                "tree",         true, false, false,  true, false,  true, opRedo },
            { "treeCompactPreview",  "tree",        false, false, false,  true, false,  true, opTreeCompactPreview },
            { "treeCompact",         "tree",         true, false, false,  true, false,  true, opTreeCompact },

            { "addSection",          "section",      true,  true, false, false, false,  true, opAddSection },
            { "duplicateSection",    "section",      true,  true, false, false, false,  true, opDuplicateSection },
            { "deleteSection",       "section",      true,  true, false, false, false,  true, opDeleteSection },
            { "updateSection",       "section",      true,  true, false, false, false,  true, opUpdateSection },
            { "moveSection",         "section",      true,  true, false, false, false,  true, opMoveSection },
            { "addMarker",           "section",      true,  true, false, false, false,  true, opAddMarker },
            { "updateMarker",        "section",      true,  true, false, false, false,  true, opUpdateMarker },
            { "deleteMarker",        "section",      true,  true, false, false, false,  true, opDeleteMarker },
            { "addSongMark",         "section",      true,  true, false, false, false,  true, opAddSongMark },
            { "updateSongMark",      "section",      true,  true, false, false, false,  true, opUpdateSongMark },
            { "deleteSongMark",      "section",      true,  true, false, false, false,  true, opDeleteSongMark },
            { "addSubsection",       "section",      true,  true, false, false, false,  true, opAddSubsection },
            { "updateSubsection",    "section",      true,  true, false, false, false,  true, opUpdateSubsection },
            { "deleteSubsection",    "section",      true,  true, false, false, false,  true, opDeleteSubsection },
            { "setVideo",            "section",      true,  true, false, false, false,  true, opSetVideo },
            { "addVideoAudio",       "media",        true,  true, false, false, false,  true, opAddVideoAudio },

            { "record",              "media",        true,  true, false, false, false, false, opRecord },
            { "monitor",             "media",        true,  true, false, false, false, false, opMonitor },
            { "inputGain",           "media",        true, false, false, false, false, false, opInputGain },
            { "inputLevel",          "media",       false, false, false, false, false, false, opInputLevel },
            { "listInputs",          "media",       false,  true, false, false, false, false, opListInputs },
            { "armTrack",            "media",        true,  true, false, false, false,  true, opArmTrack },
            { "assignInput",         "media",        true,  true, false, false, false,  true, opAssignInput },
            { "clearInput",          "media",        true,  true, false, false, false,  true, opClearInput },
            { "addClip",             "media",        true,  true, false, false, false, false, opAddClip },
            { "addMidiClip",         "media",        true,  true, false, false, false, false, opAddMidiClip },
            { "deleteClip",          "media",        true,  true, false, false, false, false, opDeleteClip },
            { "undoDelete",          "media",        true,  true, false, false, false, false, opUndoDelete },
            { "setMidiNotes",        "media",        true,  true, false, false, false, false, opSetMidiNotes },
            { "editNotes",           "media",        true,  true, false, false, false, false, opEditNotes },
            { "setControllers",      "media",        true,  true, false, false, false, false, opSetControllers },
            { "exportMidi",          "media",       false,  true, false, false, false, false, opExportMidi },
            { "quantizeClip",        "media",        true,  true, false, false, false, false, opQuantizeClip },
            { "trimClip",            "media",        true,  true, false, false, false, false, opTrimClip },
            { "moveClip",            "media",        true,  true, false, false, false, false, opMoveClip },
            { "splitClip",           "media",        true,  true, false, false, false,  true, opSplitClip },
            { "setClip",             "media",        true,  true, false, false, false,  true, opSetClip },
            { "stretchClip",         "media",        true,  true, false, false, false,  true, opStretchClip },
            { "warpClip",            "media",        true,  true, false, false, false,  true, opWarpClip },
            { "loopClip",            "media",        true,  true, false, false, false,  true, opLoopClip },
            { "duplicateClip",       "media",        true,  true, false, false, false,  true, opDuplicateClip },
            { "lastTake",            "media",       false,  true, false, false, false,  true, opLastTake },
            { "compLane",            "media",        true,  true, false, false, false,  true, opCompLane },

            { "favoriteClip",        "select",       true,  true, false,  true, false, false, opFavoriteClip },
            { "favoriteSection",     "select",       true,  true, false,  true, false, false, opFavoriteSection },

            { "render",              "processing",   true,  true, false, false, false, false, opRender },
            { "renderNode",          "processing",  false, false,  true, false, false, false, opRenderNode },
            { "renderStems",         "processing",   true,  true, false, false, false, false, opRenderStems },
            { "processClip",         "processing",   true,  true, false, false, false,  true, opProcessClip },
            { "addClipPlugin",       "processing",   true,  true, false, false, false, false, opAddClipPlugin },
            { "removeClipPlugin",    "processing",   true,  true, false, false, false, false, opRemoveClipPlugin },
            { "analyzePitch",        "processing",  false, false, false, false, false, false, opAnalyzePitch },
            { "correctPitch",        "processing",   true,  true, false, false, false,  true, opCorrectPitch },
            { "findClicks",          "processing",  false, false, false, false, false, false, opFindClicks },
            { "repairClip",          "processing",   true,  true, false, false, false,  true, opRepairClip },
            { "setClipAra",          "processing",   true,  true, false, false, false,  true, opSetClipAra },
            { "renderBatch",         "processing",   true, false, false,  true, false, false, opRenderBatch },
            { "pickInstrument",      "media",        true,  true, false, false, false,  true, opPickInstrument },
            { "analyze",             "processing",  false, false, false, false, false, false, opAnalyze },
            { "setSamples",          "processing",   true,  true, false, false, false,  true, opSetSamples },
            { "sliceSample",         "processing",   true,  true, false, false, false,  true, opSliceSample },
            { "listSamples",         "processing",  false,  true, false, false, false, false, opListSamples },
            { "sampleLibraries",     "media",       false, false, false, false, false, false, opSampleLibraries },
            { "findSamples",         "media",       false, false, false, false, false, false, opFindSamples },
            { "compareReference",    "processing",  false,  true, false, false, false, false, opCompareReference },
            { "capture",             "media",       false, false, false, false, false, false, opCapture },
            { "captureStatus",       "media",       false, false, false, false, false, false, opCaptureStatus },

            { "agentStatus",         "session",     false, false, false, false, false, false, opAgentStatus },
            { "agentStart",          "session",     false, false, false, false, false, false, opAgentStart },
            { "agentSend",           "session",     false, false, false, false, false, false, opAgentSend },
            { "agentStop",           "session",     false, false, false, false, false, false, opAgentStop },
            { "agentDismissHint",    "session",     false, false, false, false, false, false, opAgentDismissHint },
            { "agentUndo",           "tree",         true, false, false,  true, false,  true, opAgentUndo },
            { "detectSongBoundaries","processing",  false, false, false, false, false, false, opDetectSongBoundaries },
            { "saveCaptureSongs",    "media",       false, false, false, false, false, false, opSaveCaptureSongs },
            { "detectTempo",         "processing",  false, false, false, false, false, false, opDetectTempo },
            { "extractGroove",       "processing",  false, false, false, false, false, false, opExtractGroove },
            { "detectKey",           "processing",  false, false, false, false, false, false, opDetectKey },
            { "describeVoice",       "processing",  false, false, false, false, false, false, opDescribeVoice },
            { "describeTimbre",      "processing",  false, false, false, false, false, false, opDescribeTimbre },
            { "compareVoice",        "processing",  false, false, false, false, false, false, opCompareVoice },
            { "compareStems",        "processing",  false, false, false, false, false, false, opCompareStems },
            { "describeDrums",       "processing",  false, false, false, false, false, false, opDescribeDrums },
            { "compareDrums",        "processing",  false, false, false, false, false, false, opCompareDrums },
            { "analyzeStructure",    "processing",  false, false, false, false, false, false, opAnalyzeStructure },
            { "analyzeHarmony",      "processing",  false, false, false, false, false, false, opAnalyzeHarmony },
            { "findRepeats",         "processing",  false, false, false, false, false, false, opFindRepeats },
            { "audioToMidi",         "processing",  false, false, false, false, false, false, opAudioToMidi },
            { "separateStems",       "processing",  false, false, false, false, false,  true, opSeparateStems },
            { "compareClasses",      "processing",  false,  true, false, false, false,  true, opCompareClasses },
            { "describeLayers",      "processing",  false, false, false, false, false,  true, opDescribeLayers },
            { "splitLayer",          "processing",  false, false, false, false, false,  true, opSplitLayer },
            { "compareSeparated",    "processing",  false, false, false, false, false,  true, opCompareSeparated },
            { "jobStatus",           "processing",  false, false, false, false, false, false, opJobStatus },
            { "addMidiFromAudio",    "media",        true,  true, false, false, false,  true, opAddMidiFromAudio },
            { "peak",                "processing",  false,  true, false, false, false, false, opPeak },
            { "clipPeaks",           "processing",  false,  true, false, false, false, false, opClipPeaks },
            { "clipNotes",           "processing",  false,  true, false, false, false, false, opClipPeaks },   // Alias: read the notes of a MIDI clip (field test 1d looked for "pianoRoll")
            { "clipSpectrogram",     "processing",  false,  true, false, false, false, false, opClipSpectrogram },
            { "clipSpectrum",        "processing",  false,  true, false, false, false, false, opClipSpectrum },   // 3D spectrum view of an audio clip
            { "dump",                "processing",  false,  true, false, false, false, false, opDump },
            { "listPlugins",         "processing",  false, false, false, false, false, false, opListPlugins },
            { "addPlugin",           "processing",   true,  true, false, false, false, false, opAddPlugin },
            { "removePlugin",        "processing",   true,  true, false, false, false, false, opRemovePlugin },
            { "addLayer",            "processing",   true,  true, false, false, false, false, opAddLayer },
            { "setLayer",            "processing",   true,  true, false, false, false, false, opSetLayer },
            { "removeLayer",         "processing",   true,  true, false, false, false, false, opRemoveLayer },
            { "linkPlugin",          "processing",   true,  true, false, false, false, false, opLinkPlugin },
            { "setChain",            "processing",   true,  true, false, false, false, false, opSetChain },
            { "connect",             "processing",   true,  true, false, false, false, false, opConnect },
            { "disconnect",          "processing",   true,  true, false, false, false, false, opDisconnect },
            { "setEdge",             "processing",   true,  true, false, false, false, false, opSetEdge },
            { "setWet",              "processing",   true,  true, false, false, false, false, opSetWet },
            { "routing",             "processing",  false,  true, false, false, false, false, opRouting },
            { "setParameter",        "processing",   true,  true, false, false, false, false, opSetParameter },
            { "setModulation",       "processing",   true,  true, false, false, false, false, opSetModulation },
            { "setCable",            "processing",   true,  true, false, false, false, false, opSetCable },
            { "renamePlugin",        "processing",   true,  true, false, false, false, false, opRenamePlugin },
            { "pluginWindow",        "processing",  false,  true, false, false, false, false, opPluginWindow },
            { "pluginWindowSim",     "processing",  false,  true, false, false, false, false, opPluginWindowSim },
            { "reloadPlugin",        "processing",  false,  true, false, false, false, false, opReloadPlugin },
            { "pluginHosting",       "processing",   true,  true, false, false, false, false, opPluginHosting },
            { "listParameters",      "processing",  false,  true, false, false, false, false, opListParameters },
            { "pluginInfo",          "processing",  false,  true, false, false, false, false, opPluginInfo },
            { "previewPlugin",       "processing",  false,  true, false, false, false, false, opPreviewPlugin },   // listen to a plugin before adding it
            { "listPresets",         "processing",  false,  true, false, false, false, false, opListPresets },
            { "loadPreset",          "processing",   true,  true, false, false, false, false, opLoadPreset },
            { "savePreset",          "processing",  false,  true, false, false, false, false, opSavePreset },
            { "findPresets",         "processing",  false, false, false, false, false, false, opFindPresets },
            { "matchSound",          "processing",  false,  true, false, false, false, false, opMatchSound },
            { "tuneSound",           "processing",  false,  true, false, false, false, false, opTuneSound },
            { "setPluginFile",       "processing",   true,  true, false, false, false, false, opSetPluginFile },
            { "setControllerNames",  "processing",   true,  true, false, false, false, false, opSetControllerNames },
            { "listAutomatable",     "processing",  false,  true, false, false, false, false, opListAutomatable },
            { "automation",          "processing",  false,  true, false, false, false, false, opAutomation },
            { "setAutomation",       "processing",   true,  true, false, false, false, false, opSetAutomation },
            { "clearAutomation",     "processing",   true,  true, false, false, false, false, opClearAutomation },
            { "setModifier",         "processing",   true,  true, false, false, false, false, opSetModifier },
            { "clearModifier",       "processing",   true,  true, false, false, false, false, opClearModifier },
            { "automationRecord",    "processing",   true,  true, false, false, false, false, opAutomationRecord },
            { "captureAutomation",   "processing",   true,  true, false, false, false, false, opCaptureAutomation },
            { "freezeTrack",         "processing",   true,  true, false, false, false,  true, opFreezeTrack },
            { "flattenTrack",        "processing",   true,  true, false, false, false,  true, opFlattenTrack },
            { "createGroup",         "processing",   true,  true, false, false, false, false, opCreateGroup },
            { "setGroup",            "processing",   true,  true, false, false, false, false, opSetGroup },
            { "removeGroup",         "processing",   true,  true, false, false, false, false, opRemoveGroup },

            { "saveRecipe",          "recipes",     false, false, false,  true, false, false, opSaveRecipe },
            { "recipeInfo",          "recipes",     false, false, false, false, false, false, opRecipeInfo },
            { "findRecipes",         "recipes",     false, false, false, false, false, false, opFindRecipes },
            { "applyRecipe",         "recipes",      true, false, false,  true, false,  true, opApplyRecipe },
            { "rateRecipe",          "recipes",     false, false, false, false, false, false, opRateRecipe },

            { "saveTrackPreset",     "recipes",     false, false, false,  true, false,  true, opSaveTrackPreset },
            { "listTrackPresets",    "recipes",     false, false, false, false, false, false, opListTrackPresets },
            { "loadTrackPreset",     "recipes",      true, false, false,  true, false,  true, opLoadTrackPreset },
            { "deleteTrackPreset",   "recipes",     false, false, false, false, false, false, opDeleteTrackPreset },

            { "state",               "view",        false,  true, false, false, false, false, opState },
            { "play",                "view",         true,  true, false, false, false, false, opPlay },
            { "playCursor",          "view",        false,  true, false, false, false, false, opPlayCursor },
            { "loop",                "view",         true,  true, false, false, false, false, opLoop },
            { "position",            "view",        false,  true, false, false, false, false, opPosition },
            { "trackMix",            "view",         true,  true, false, false, false, false, opTrackMix },
            { "groupMix",            "view",         true,  true, false, false, false, false, opGroupMix },
            { "mainMix",             "view",         true,  true, false, false, false, false, opMainMix },
            { "listMixSnapshots",    "view",        false, false,  true, false, false, false, opListMixSnapshots },
            { "saveMixSnapshot",     "view",        false, false, false,  true, false, false, opSaveMixSnapshot },
            { "recallMixSnapshot",   "view",         true, false, false,  true, false,  true, opRecallMixSnapshot },
            { "deleteMixSnapshot",   "view",        false, false,  true, false, false, false, opDeleteMixSnapshot },
            { "levels",              "view",        false,  true, false, false, false, false, opLevels },
            { "liveAnalyzer",        "view",        false,  true, false, false, false, false, opLiveAnalyzer },
            { "laneActive",          "view",         true,  true, false, false, false, false, opLaneActive },

            { "interfaceState",      "interface",   false, false, false, false, false, false, opInterfaceState },
            { "setInterface",        "interface",    true, false, false, false, false, false, opSetInterface },
            { "interfaceMeters",     "interface",   false, false, false, false, false, false, opInterfaceMeters },
            { "audioSettings",       "session",      true, false, false, false, false,  true, opAudioSettings },
            { "interfaceSim",        "interface",    true, false, false, false, false, false, opInterfaceSim },
            { "oscSettings",         "session",      true, false, false, false, false, false, opOscSettings },
            { "midiSync",            "session",      true, false, false, false, false, false, opMidiSync },
            { "midiChase",           "session",      true, false, false, false, false, false, opMidiChase },
            { "abletonLink",         "session",      true, false, false, false, false, false, opAbletonLink },
            { "push2",               "session",      true, false, false, false, false, false, opPush2 },
            { "midiLearn",           "session",      true, false, false,  true, false, false, opMidiLearn },
            { "mackie",              "session",      true, false, false, false, false, false, opMackie },
        };

        return table;
    }

    const OpDef* findOp (const juce::String& name)
    {
        for (auto& def : opTable())
            if (name == def.name)
                return &def;

        return nullptr;
    }

    // Solo and mute are listening aids (decision 2026-10-20): a trackMix with only
    // solo/mute books no action, does not branch (playback keeps
    // running), is no undo step and does not save. Before, solo on
    // a second track created a node via auto-branch and reloaded the edit.
    // Same for trackMix without values (query; field test 1g: created a node),
    // and groupMix the same way (groups/submix: mute and solo of the group).
    static bool isListeningOnly (const juce::String& op, const juce::var& cmd)
    {
        return (op == "trackMix" || op == "mainMix" || (op == "groupMix" && ! cmd.hasProperty ("name")))
            && ! cmd.hasProperty ("volumeDb") && ! cmd.hasProperty ("pan");
    }

    // Mutating ops that leave the song as it is: they count up stateVersion
    // but keep the song version — an assessment of the song goal stays
    // current after them.
    static bool changesSong (const juce::String& op, const juce::var& cmd)
    {
        static const juce::StringArray keep {
            // listening and exporting
            "play", "loop", "monitor", "render", "renderStems", "renderBatch",
            // load another state, which brings its own song version
            "treeOpen", "treeClose", "openTestProject", "switchProject", "treeBranch", "treeCheckout", "treeDelete",
            "undo", "redo", "agentUndo",
            "treeCompact",   // renews it per node it cuts
            // notes on the tree
            "treeTerminate", "treeFavorite", "treeLabel", "treeNote", "treeSettings",
            // inputs, devices and settings
            "quit", "createDir", "inputGain", "armTrack", "assignInput", "clearInput", "automationRecord", "pluginHosting",
            "setInterface", "interfaceSim", "audioSettings", "oscSettings", "midiSync", "midiChase", "push2", "midiLearn", "mackie"
        };
        return ! keep.contains (op) && ! isListeningOnly (op, cmd);
    }

    // audioSettings/oscSettings/midiSync/midiChase/abletonLink without values only read: no version (otherwise
    // the UI showed "Refresh" after opening the audio popover)
    static bool isSettingsRead (const juce::String& op, const juce::var& cmd)
    {
        if (op == "audioSettings")
            return ! cmd.hasProperty ("bufferSize") && ! cmd.hasProperty ("sampleRate") && ! cmd.hasProperty ("recordBitDepth")
                && ! cmd.hasProperty ("inputDevice") && ! cmd.hasProperty ("outputDevice");

        if (op == "automationRecord")
            return ! cmd.hasProperty ("mode");

        if (op == "oscSettings")
            return ! cmd.hasProperty ("enabled") && ! cmd.hasProperty ("port") && ! cmd.hasProperty ("address") && ! cmd.hasProperty ("allow");

        if (op == "midiSync")
            return ! cmd.hasProperty ("port") && ! cmd.hasProperty ("mtc") && ! cmd.hasProperty ("clock") && ! cmd.hasProperty ("mtcFps");

        if (op == "midiChase")   // the test source changes no setting either
            return ! cmd.hasProperty ("port");

        if (op == "abletonLink")   // session tempo and test app are no settings
            return ! cmd.hasProperty ("enabled") && ! cmd.hasProperty ("startStop") && ! cmd.hasProperty ("lead");

        if (op == "push2")
            return ! cmd.hasProperty ("enabled") && ! cmd.hasProperty ("port") && ! cmd.hasProperty ("track");

        if (op == "midiLearn")
            return ! cmd.hasProperty ("learn") && ! cmd.hasProperty ("map") && ! cmd.hasProperty ("unmap");

        if (op == "mackie")
            return ! cmd.hasProperty ("input") && ! cmd.hasProperty ("output") && ! cmd.hasProperty ("extenders")
                && ! cmd.hasProperty ("mode") && ! cmd.hasProperty ("track");

        return false;
    }

    // Kind of node action an op records ("" = none) — known
    // in advance, so the auto-branch happens before the side effects.
    // New ops that call recordNodeAction belong in here.
    juce::String actionKindOf (DawdContext& ctx, const juce::String& op, const juce::var& cmd)
    {
        if (isListeningOnly (op, cmd))
            return {};

        static const std::map<juce::String, juce::String> kinds = {
            { "addSection", "collect" }, { "updateSection", "collect" }, { "moveSection", "collect" },
            { "addClip", "collect" }, { "addMidiClip", "collect" }, { "pickInstrument", "collect" },
            { "favoriteClip", "select" }, { "favoriteSection", "select" },
            { "deleteClip", "process" }, { "deleteTrack", "process" }, { "trimClip", "process" }, { "moveClip", "process" },
            { "setMidiNotes", "process" }, { "editNotes", "process" }, { "setControllers", "process" }, { "quantizeClip", "process" }, { "addPlugin", "process" }, { "removePlugin", "process" },
            { "addLayer", "process" }, { "setLayer", "process" }, { "removeLayer", "process" },
            { "linkPlugin", "process" }, { "setChain", "process" }, { "connect", "process" },
            { "disconnect", "process" }, { "setAutomation", "process" }, { "clearAutomation", "process" },
            { "setModifier", "process" }, { "clearModifier", "process" },
            { "setSamples", "process" }, { "sliceSample", "process" }, { "splitClip", "process" }, { "duplicateClip", "process" }, { "setClip", "process" }, { "stretchClip", "process" },
            { "warpClip", "process" }, { "loopClip", "process" }, { "processClip", "process" },
            { "addClipPlugin", "process" }, { "removeClipPlugin", "process" }, { "correctPitch", "process" }, { "repairClip", "process" }, { "setClipAra", "process" },
            { "duplicateSection", "collect" }, { "deleteSection", "process" }, { "addMidiFromAudio", "collect" },
            { "addMarker", "collect" }, { "updateMarker", "collect" }, { "deleteMarker", "process" },
            { "addSubsection", "collect" }, { "updateSubsection", "collect" }, { "deleteSubsection", "process" },
            { "setVideo", "collect" }, { "addVideoAudio", "collect" },
            // Fine-tuning: counts as an action (coalesced per module/track),
            // so the tree shows what was worked on
            { "setParameter", "process" }, { "setModulation", "process" }, { "setCable", "process" }, { "loadPreset", "process" }, { "setPluginFile", "process" }, { "setControllerNames", "process" },
            { "setWet", "process" }, { "setEdge", "process" }, { "trackMix", "process" },
            { "freezeTrack", "process" }, { "flattenTrack", "process" }, { "compLane", "process" },
            { "createGroup", "process" }, { "setGroup", "process" }, { "removeGroup", "process" }, { "groupMix", "process" },
            { "mainMix", "process" }, { "recallMixSnapshot", "process" },
            { "loadTrackPreset", "collect" },
        };

        // record counts at the start (the collect action comes at stop),
        // createTrack only with an instrument
        if (op == "record")
        {
            auto on = cmd.getProperty ("on", {});
            return (on.isVoid() ? ! isRecording (ctx) : (bool) on) ? "collect" : "";
        }

        if (op == "createTrack")
            return cmd.hasProperty ("instrument") ? "collect" : "";

        // Plugin window: only closing after a change in the editor
        if (op == "pluginWindow")
            return closesChangedPluginWindow (ctx, cmd) ? "process" : "";

        auto it = kinds.find (op);
        return it != kinds.end() ? it->second : juce::String();
    }

    namespace
    {
        // Clip editing while collecting is arranging, not a new variant:
        // in a collect node these process ops start no child node
        // (field test 1: every duplicateClip between two inserts made the
        // tree deeper). Sound (plugins, routing, automation) still branches.
        bool isArrangementEdit (const juce::String& op)
        {
            static const juce::StringArray ops { "deleteClip", "undoDelete", "trimClip", "moveClip", "splitClip",
                                                 "duplicateClip", "setMidiNotes", "editNotes", "setControllers", "quantizeClip", "setClip", "stretchClip", "warpClip", "loopClip", "deleteSection", "compLane", "deleteMarker" };
            return ops.contains (op);
        }

        // ---- Focus: what an op works on ------------------------------
        // "t<i>" = group track i (notes, clips, levels, the modules of its
        // chain), "song" = sections, master chain, modules of several tracks,
        // "new" = a track that is only being created, "" = no focus. Field test
        // 1d: one node held 24 actions across all tracks — a change of
        // focus now creates a child node.
        juce::String trackFocus (te::Edit& edit, int ti)
        {
            auto tracks = userTracks (edit);

            if (ti < 0 || ti >= tracks.size())
                return "new";

            auto* g = laneGroupOf (*tracks[ti]) != nullptr ? laneGroupOf (*tracks[ti]) : tracks[ti];
            return "t" + juce::String (tracks.indexOf (g));
        }

        juce::String nodeFocus (te::Edit& edit, const juce::String& id)
        {
            if (id == "main" || id.startsWithChar ('g'))   // a group belongs to several tracks
                return "song";

            if (id.startsWithChar ('t'))
                return trackFocus (edit, id.substring (1).getIntValue());

            // Plugin at a clip (id or name): the track of the clip
            te::AudioClipBase* clip = nullptr;

            if (findClipPlugin (edit, id, &clip) != nullptr)
                if (auto* t = dynamic_cast<te::AudioTrack*> (clip->getTrack()))
                    return trackFocus (edit, userTracks (edit).indexOf (t));

            // ARA editor of a clip
            if (auto* ac = findAraClip (edit, id))
                if (auto* t = dynamic_cast<te::AudioTrack*> (ac->getTrack()))
                    return trackFocus (edit, userTracks (edit).indexOf (t));

            if (! id.startsWithChar ('p') || isMasterModule (edit, id))
                return id.startsWithChar ('p') ? "song" : "";

            // Which tracks reach the module? One = its focus, several = song
            juce::StringArray feeders;
            auto tracks = userTracks (edit);

            for (int i = 0; i < tracks.size(); ++i)
            {
                if (laneGroupOf (*tracks[i]) != nullptr)
                    continue;

                juce::StringArray seen, todo { "t" + juce::String (i) };

                while (! todo.isEmpty())
                {
                    auto n = todo[0];
                    todo.remove (0);

                    if (n == "main" || seen.contains (n))
                        continue;

                    seen.add (n);

                    if (n == id)
                    {
                        feeders.add ("t" + juce::String (i));
                        break;
                    }

                    todo.addArray (targetsOf (edit, findRouteNode (edit, n)));
                }
            }

            return feeders.size() == 1 ? feeders[0] : feeders.size() > 1 ? juce::String ("song") : juce::String();
        }

        juce::String focusOf (DawdContext& ctx, const juce::String& op, const juce::var& cmd)
        {
            auto& edit = *ctx.edit;
            static const juce::StringArray songOps { "addSection", "updateSection", "moveSection", "duplicateSection", "deleteSection", "favoriteSection",
                                                     "addMarker", "updateMarker", "deleteMarker", "addSubsection", "updateSubsection", "deleteSubsection",
                                                     "setVideo", "deleteTrack" };

            if (songOps.contains (op))
                return "song";

            if (op == "createTrack" || op == "addVideoAudio" || op == "loadTrackPreset")
                return "new";

            if (op == "createGroup" || op == "removeGroup" || op == "groupMix" || op == "mainMix" || op == "recallMixSnapshot"
                || ((op == "setChain" || op == "addPlugin" || op == "linkPlugin") && cmd.hasProperty ("group")))
                return "song";

            // Into the chain of a track: that track, not the one of the linked module
            if (op == "linkPlugin" && cmd.getProperty ("at", {}).toString() == "chain")
                return trackFocus (edit, (int) cmd.getProperty ("track", -1));

            if (op == "addPlugin")
            {
                if (cmd.getProperty ("at", {}).toString() == "master")
                    return "song";

                if (cmd.hasProperty ("after"))
                    return nodeFocus (edit, cmd.getProperty ("after", {}).toString());

                return cmd.hasProperty ("track") ? trackFocus (edit, (int) cmd.getProperty ("track", -1)) : juce::String();
            }

            if (op == "addClipPlugin" || op == "setClipAra")   // plugin is the name of the new plugin here
                return trackFocus (edit, (int) cmd.getProperty ("track", -1));

            if (op == "connect" || op == "disconnect" || op == "setEdge")
                return nodeFocus (edit, cmd.getProperty ("from", {}).toString());

            if (op == "setAutomation" || op == "clearAutomation" || op == "setModifier" || op == "clearModifier")
                return nodeFocus (edit, cmd.getProperty ("param", {}).toString().upToFirstOccurrenceOf (".", false, false));

            if (op == "addMidiFromAudio")
                return trackFocus (edit, (int) cmd.getProperty ("insertTrack", -1));

            // compLane {ranges}: the takes of one track (the first range names it)
            if (op == "compLane" && cmd.hasProperty ("ranges"))
            {
                auto* list = cmd.getProperty ("ranges", {}).getArray();

                if (list == nullptr || list->isEmpty())
                    return {};

                auto t = list->getReference (0).getProperty ("track", {});
                return trackFocus (edit, t.isString() ? trackIndexFor (edit, t.toString()) : (t.isVoid() ? -1 : (int) (double) t));
            }

            if (cmd.hasProperty ("plugin"))
                return nodeFocus (edit, cmd.getProperty ("plugin", {}).toString());

            if (cmd.hasProperty ("track"))
                return trackFocus (edit, (int) cmd.getProperty ("track", -1));

            return {};
        }

        // Frozen track (ops/Freeze.cpp): material and chain are in the
        // rendered audio — an op on them would not be audible. Still
        // allowed: freeze itself, listening, fader/pan with automation and the
        // level of the edges after the last module of the chain.
        juce::String frozenGuard (DawdContext& ctx, const juce::String& op, const juce::var& cmd)
        {
            static const juce::StringArray free { "freezeTrack", "flattenTrack", "trackMix", "favoriteClip", "setGroup" };   // setGroup: edges after the chain
            static const juce::StringArray noAction { "laneActive", "armTrack", "assignInput" };

            if (ctx.edit == nullptr || free.contains (op) || (actionKindOf (ctx, op, cmd).isEmpty() && ! noAction.contains (op))
                || clipTracks (*ctx.edit).size() == userTracks (*ctx.edit).size())   // no freeze track
                return {};

            const auto param = cmd.getProperty ("param", {}).toString();

            if ((op == "setAutomation" || op == "clearAutomation" || op == "setModifier" || op == "clearModifier")
                && param.startsWithChar ('t')
                && (param.endsWith (".volume") || param.endsWith (".pan")))
                return {};

            const auto focus = focusOf (ctx, op, cmd);

            if (! focus.startsWithChar ('t'))
                return {};

            auto err = frozenTrackError (ctx, focus.substring (1).getIntValue());

            // moveClip/duplicateClip onto another track: that one too
            if (err.isEmpty() && cmd.hasProperty ("toTrack"))
                if (auto to = trackFocus (*ctx.edit, (int) (double) cmd.getProperty ("toTrack", -1.0)); to.startsWithChar ('t'))
                    err = frozenTrackError (ctx, to.substring (1).getIntValue());

            if (err.isNotEmpty() && op == "setEdge")
            {
                juce::StringArray complex, sends;
                auto chain = ownChainOf (*ctx.edit, focus, complex, sends);

                if (! chain.isEmpty() && cmd.getProperty ("from", {}).toString() == chain[chain.size() - 1])
                    return {};
            }

            return err;
        }

        // Label of a focus node: "Bass: Sound", "Song: Arrangement" (English,
        // labels of saved projects stay as they are)
        juce::String focusLabel (DawdContext& ctx, const juce::String& op, const juce::String& focus)
        {
            static const juce::StringArray notes { "addClip", "addMidiClip", "setMidiNotes", "editNotes", "setControllers", "quantizeClip", "deleteClip", "trimClip", "moveClip",
                                                   "splitClip", "duplicateClip", "setClip", "stretchClip", "warpClip", "loopClip", "addMidiFromAudio", "createTrack", "pickInstrument", "compLane", "addVideoAudio", "loadTrackPreset" };
            static const juce::StringArray mix { "trackMix", "setWet", "setEdge", "connect", "disconnect", "createGroup", "setGroup", "removeGroup", "groupMix", "mainMix" };
            static const juce::StringArray song { "addSection", "updateSection", "moveSection", "duplicateSection", "deleteSection",
                                                  "addMarker", "updateMarker", "deleteMarker", "addSubsection", "updateSubsection", "deleteSubsection",
                                                     "setVideo", "deleteTrack" };
            static const juce::StringArray favorites { "favoriteClip", "favoriteSection" };
            auto what = song.contains (op) ? juce::String ("Arrangement") : notes.contains (op) ? juce::String ("Notes")
                      : mix.contains (op) ? juce::String ("Mix") : favorites.contains (op) ? juce::String ("Favorites") : juce::String ("Sound");
            juce::String who = "Song";

            if (focus.startsWithChar ('t'))
            {
                auto tracks = userTracks (*ctx.edit);
                auto i = focus.substring (1).getIntValue();
                who = i >= 0 && i < tracks.size() ? tracks[i]->getName() : focus;
            }
            else if (focus == "new")
                who = juce::String ("New track");

            return who + ": " + what;
        }

        // Mix level (field test 2/3): fader/pan and clip gain are balance
        // between the tracks — one node "Song: Mix" instead of one per track
        // (five trackMix in one batch gave five nodes; a trackMix
        // silently landed in the notes node of its track). Only in the sound node
        // of the same track does it stay there (fine-tuning after building the sound).
        // Only for the tree: the freeze guard still checks the track (focusOf).
        bool isMixEdit (const juce::String& op, const juce::var& cmd)
        {
            if (op == "trackMix")
                return cmd.hasProperty ("volumeDb") || cmd.hasProperty ("pan");

            if (op == "recallMixSnapshot")   // the whole mix at once: "Song: Mix"
                return true;

            if (op != "setClip" || ! cmd.hasProperty ("gainDb"))
                return false;

            for (auto key : { "fadeIn", "fadeOut", "fadeCurve", "transpose", "reverse", "normalize", "crossfade" })
                if (cmd.hasProperty (key))
                    return false;

            return true;
        }

        // Auto-branch: the current node is acted and has a different kind
        // (that of its first action) or a different focus — the action
        // gets a child node. Returns: new node id, 0 = no branch
        // needed, -1 = error (err); dryRun: only 1 = a branch would follow
        int autoBranchFor (DawdContext& ctx, const juce::String& op, const juce::String& kind, const juce::String& focus,
                           bool mixEdit, juce::var& err, bool dryRun = false)
        {
            const auto labelOp = mixEdit ? juce::String ("trackMix") : op;

            if (kind.isEmpty() || ! ctx.tree || ! ctx.tree->autoBranch || ctx.edit == nullptr)
                return 0;

            auto* cur = ctx.tree->find (ctx.tree->current);

            if (cur == nullptr || ! cur->isActed())
                return 0;

            const auto firstKind = cur->actions.getReference (0).kind;
            bool kindChange = firstKind != kind;

            if (firstKind == "collect" && kind == "process" && isArrangementEdit (op))
                kindChange = false;

            // Replacing a clip = deleteClip + addMidiClip: a node of pure
            // clip edits also takes the insert on the same track
            // (field test 3: deleteClip created its own node, the
            // insert after it yet another)
            if (firstKind == "process" && kind == "collect" && op != "addSection")
            {
                bool onlyClipEdits = true;

                for (auto& a : cur->actions)
                    onlyClipEdits = onlyClipEdits && isArrangementEdit (a.op);

                if (onlyClipEdits)
                    kindChange = false;
            }

            // Song level: "Song: Mix" (levels) and the other song work
            // (master chain, shared modules) are separate steps
            if (focus == "song" && cur->focus == "song")
            {
                const auto& a0 = cur->actions.getReference (0);

                if ((a0.op == "trackMix" || isMixEdit (a0.op, a0.params)) != mixEdit)
                    kindChange = true;
            }

            const bool focusChange = cur->focus.isNotEmpty() && focus.isNotEmpty() && focus != cur->focus;

            // A note written after the node's last action closes the node:
            // the next action gets a child node even with the same kind and
            // focus (field test: an addPlugin landed in the final node that
            // was already rendered and described)
            const bool closedByNote = cur->note.isNotEmpty() && cur->noteUpdated.isNotEmpty()
                                   && juce::Time::fromISO8601 (cur->noteUpdated)
                                          >= juce::Time::fromISO8601 (cur->actions.getLast().created);

            if (! kindChange && ! focusChange && ! closedByNote)
                return 0;

            // Only if the loaded edit is the node's — a loose edit
            // (newEdit) belongs to no node, a branch would discard it
            if (editFilePath (*ctx.edit)
                    != ctx.tree->projectDir.getChildFile (cur->file))
                return 0;

            if (dryRun)
                return 1;

            auto label = focus.isNotEmpty() ? focusLabel (ctx, labelOp, focus) : kind + " " + juce::String (ctx.tree->nextId);
            auto o = new juce::DynamicObject();
            o->setProperty ("label", label);
            auto r = opTreeBranch (ctx, juce::var (o));

            if (! (bool) r.getProperty ("ok", false))
            {
                err = r;
                return -1;
            }

            auto id = (int) r.getProperty ("node", 0);

            if (auto* n = ctx.tree->find (id))
            {
                n->autoCreated = true;
                ctx.tree->save();
            }

            return id;
        }
    }

    namespace
    {
        // What a command of the chat agent changed, for the list of the chat
        // step and the marks in the Flow UI: op, track and clip by name,
        // module (id and name), parameter, section. Read after the op.
        juce::var chatChange (DawdContext& ctx, const juce::String& op, const juce::var& cmdIn,
                              const juce::var& cmd, const juce::var& result)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("op", op);
            o->setProperty ("version", ctx.stateVersion);

            if (ctx.tree)
                o->setProperty ("node", ctx.tree->current);

            if (ctx.edit == nullptr)
                return juce::var (o);

            auto& edit = *ctx.edit;
            auto tracks = userTracks (edit);
            int idx = -1;

            if (op == "createTrack" || op == "loadTrackPreset")
                idx = (int) result.getProperty ("index", -1);
            else if (op == "applyRecipe")   // the given or the new track
                idx = (int) result.getProperty ("bound", {}).getProperty ("$track", -1);
            else if (op == "record")
                idx = (int) result.getProperty ("laneOf", -1);
            else if (op == "deleteTrack")   // gone: its index names the next track now
                o->setProperty ("track", result.getProperty ("track", {}));
            else if (cmd.hasProperty ("toTrack") && result.hasProperty ("track"))   // where the clip is now
                idx = (int) result.getProperty ("track", -1);
            else if (auto t = cmd.getProperty ("track", {}); t.isInt() || t.isDouble())
                idx = (int) t;

            if (idx >= 0 && idx < tracks.size())
                o->setProperty ("track", tracks[idx]->getName());
            else if (auto t = cmdIn.getProperty ("track", {}); t.isString())
                o->setProperty ("track", t);

            static const juce::StringArray clipOps {
                "addClip", "addMidiClip", "setClip", "moveClip", "trimClip", "splitClip", "duplicateClip", "deleteClip",
                "setMidiNotes", "editNotes", "setControllers", "quantizeClip", "favoriteClip", "stretchClip", "warpClip",
                "loopClip", "processClip", "addClipPlugin", "removeClipPlugin", "correctPitch", "repairClip", "setClipAra" };

            if (clipOps.contains (op))
                if (auto n = cmd.getProperty ("name", {}).toString(); n.isNotEmpty())
                    o->setProperty ("clip", op == "moveClip" ? result.getProperty ("name", n) : juce::var (n));

            // Module: the new one (addPlugin, addClipPlugin) or the addressed one
            auto id = op == "addPlugin" || op == "addLayer" || op == "addClipPlugin" ? result.getProperty ("id", {}).toString()
                                                                 : cmd.getProperty ("plugin", {}).toString();

            if (id.isNotEmpty())
            {
                o->setProperty ("plugin", id);

                if (auto* mt = findModuleTrack (edit, id))
                {
                    auto label = moduleLabel (*mt);
                    auto* p = modulePlugin (*mt);
                    o->setProperty ("pluginName", label.isNotEmpty() ? label : p != nullptr ? pluginDisplayName (*p) : id);
                }
                else if (auto n = cmdIn.getProperty ("plugin", result.getProperty ("name", {})).toString(); n.isNotEmpty())
                    o->setProperty ("pluginName", n);   // removed: the name it had
            }

            if (auto param = cmd.getProperty (op == "setParameter" ? "name" : "param", {}).toString(); param.isNotEmpty())
                o->setProperty ("param", param);

            static const juce::StringArray sectionOps { "addSection", "updateSection", "moveSection", "deleteSection", "duplicateSection" };

            if (auto sec = cmd.getProperty (sectionOps.contains (op) ? "name" : "section", {}); sec.isString())
                o->setProperty ("section", sec);

            if (op == "addSongMark" || op == "updateSongMark" || op == "deleteSongMark")
                o->setProperty ("songMark", op == "addSongMark" ? result.getProperty ("id", {}) : cmd.getProperty ("id", {}));

            if (op == "addSubsection" || op == "updateSubsection" || op == "deleteSubsection")
                o->setProperty ("subsection", op == "deleteSubsection" ? cmd.getProperty ("name", {}) : result.getProperty ("name", {}));

            return juce::var (o);
        }
    }

    // Commands that hold others off while they run (songOpDepth). Not the
    // renders: they change nothing, and a long one would block all editing
    static bool holdsSong (const juce::String& op)
    {
        static const juce::StringArray free { "play", "stop", "quit", "render", "renderStems", "renderBatch" };
        return ! free.contains (op);
    }

    // Commands that wait for a running one. Playback and quit never wait;
    // batch and the sound jobs count as read-only but change the song
    static bool waitsForSong (const juce::String& op, const juce::var& cmd)
    {
        if (op == "play" || op == "stop" || op == "quit")
            return false;

        if (op == "batch" || op == "matchSound" || op == "tuneSound")
            return true;

        auto* def = findOp (op);
        return def != nullptr && def->mutating && ! isSettingsRead (op, cmd);
    }

    static void postHeldCommand (DawdContext& ctx)
    {
        callWhenSwappedBack (ctx, [&ctx]
        {
            // Still or again inside a command: its end posts the next try
            if (ctx.songOpDepth > 0 || ctx.heldCommands.empty())
                return;

            auto fn = std::move (ctx.heldCommands.front());
            ctx.heldCommands.pop_front();
            fn();

            if (! ctx.heldCommands.empty())
                postHeldCommand (ctx);
        });
    }

    void runCommandWhenFree (DawdContext& ctx, const juce::String& op, const juce::var& cmd, std::function<void()> fn)
    {
        callWhenSwappedBack (ctx, [&ctx, op, cmd, fn]
        {
            if (waitsForSong (op, cmd) && (ctx.songOpDepth > 0 || ! ctx.heldCommands.empty()))
                ctx.heldCommands.push_back (fn);
            else
                fn();
        });
    }

    juce::var executeOp (DawdContext& ctx, const juce::String& op, const juce::var& cmdIn)
    {
        // Command of the chat agent (its MCP server marks it with agentChat):
        // runs without the mark as the current step of the chat — its undo
        // steps and changes belong to that step (agentStatus turns, agentUndo).
        // Nested commands (batch) inherit it.
        if (cmdIn.isObject() && cmdIn.hasProperty ("agentChat"))
        {
            auto plain = cmdIn.clone();
            plain.getDynamicObject()->removeProperty ("agentChat");
            const auto outer = ctx.chatTurn;
            ctx.chatTurn = ctx.agent->turn();
            auto r = executeOp (ctx, op, plain);
            ctx.chatTurn = outer;
            return r;
        }

        // Several open projects: a command with "project" for a parked
        // project runs swapped in (ops/Projects.cpp) and comes back here
        {
            bool handled = false;
            auto addressed = runInProject (ctx, op, cmdIn, handled);

            if (handled)
            {
                if (! addressed.hasProperty ("version"))   // refused, or treeClose of a parked project
                {
                    const bool ok = addressed.getProperty ("ok", false);

                    if (ok)
                        ++ctx.stateVersion;

                    if (guideAfterOp (ctx, op, cmdIn, ok))
                        addressed.getDynamicObject()->setProperty ("guide", guideView (ctx));

                    addressed.getDynamicObject()->setProperty ("version", ctx.stateVersion);
                    appendEvent (ctx, op, cmdIn, addressed);
                }

                if (ctx.addressDepth == 0)
                    noteForAgentSend (ctx);

                return addressed;
            }
        }

        // Input as a row of the routing matrix: connect/disconnect {from:
        // "in:<name>", to: track} is assignInput/clearInput {track, input} —
        // the engine targets an input device at a track, never at a bus
        if (ctx.edit != nullptr && (op == "connect" || op == "disconnect") && cmdIn.isObject()
            && cmdIn.getProperty ("from", {}).toString().startsWith ("in:")
            && ! cmdIn.hasProperty ("feedback") && ! cmdIn.hasProperty ("sidechain"))
        {
            auto to = cmdIn.getProperty ("to", {}).toString();
            auto* o = new juce::DynamicObject();
            o->setProperty ("input", cmdIn.getProperty ("from", {}).toString().substring (3));
            o->setProperty ("edge", true);

            if (to.startsWithChar ('t') && to.length() > 1 && to.substring (1).containsOnly ("0123456789"))
                o->setProperty ("track", to.substring (1).getIntValue());
            else if (to == "main" || moduleIdFor (*ctx.edit, to).isNotEmpty() || groupIdFor (*ctx.edit, to).isNotEmpty()
                     || ((to.startsWithChar ('p') || to.startsWithChar ('g')) && to.length() > 1 && to.substring (1).containsOnly ("0123456789")))
                o->setProperty ("targetError", inputTargetReason);
            else
                o->setProperty ("track", to);   // a track name, resolved like every track

            if (cmdIn.hasProperty ("project"))
                o->setProperty ("project", cmdIn.getProperty ("project", {}));

            return executeOp (ctx, op == "connect" ? "assignInput" : "clearInput", juce::var (o));
        }

        auto* def = findOp (op);
        juce::var result;

        // Load status (GET /progress): every op except the display polls is
        // "busy" while it holds the message thread
        const bool displayPoll = op == "position" || op == "inputLevel" || op == "levels" || op == "liveAnalyzer" || op == "interfaceMeters";

        struct BusyScope
        {
            LoadStatus* s;
            BusyScope (LoadStatus* st, const juce::String& o) : s (st) { if (s != nullptr) s->begin (o); }
            ~BusyScope() { if (s != nullptr) s->end(); }
        } busy (displayPoll ? nullptr : &ctx.load, op);

        // Module names (renamePlugin) as address: plugin/from/to/after with
        // a name become the id — every op understands names, node actions
        // and log still store ids
        auto cmd = cmdIn;

        // A track name that matches no track is an error before the handler —
        // left as a string, the handler would read it as index 0 and change
        // the first track (unknown name in trackMix hit track 0)
        juce::String unknownTrack;

        if (ctx.edit != nullptr && cmdIn.isObject())
            for (auto key : { "track", "insertTrack", "toTrack" })
                if (auto v = cmdIn.getProperty (key, {}); v.isString() && ! v.toString().containsOnly ("-0123456789"))
                {
                    if (auto idx = trackIndexFor (*ctx.edit, v.toString()); idx >= 0)
                    {
                        if (cmd.getDynamicObject() == cmdIn.getDynamicObject())
                            cmd = cmdIn.clone();

                        cmd.getDynamicObject()->setProperty (key, idx);
                    }
                    else if (unknownTrack.isEmpty())
                        unknownTrack = v.toString();
                }

        // The other side of a comparison (compareVoice, compareDrums,
        // matchSound …) can be a track too: reference {track}
        if (ctx.edit != nullptr && cmdIn.isObject())
            if (auto v = cmdIn.getProperty ("reference", {}).getProperty ("track", {}); v.isString() && ! v.toString().containsOnly ("-0123456789"))
            {
                if (auto idx = trackIndexFor (*ctx.edit, v.toString()); idx >= 0)
                {
                    if (cmd.getDynamicObject() == cmdIn.getDynamicObject())
                        cmd = cmdIn.clone();

                    cmd.getProperty ("reference", {}).getDynamicObject()->setProperty ("track", idx);
                }
                else if (unknownTrack.isEmpty())
                    unknownTrack = v.toString();
            }

        // Clip by track name: if the clip is not on the track but
        // on one of its lanes ("Bass.1"), the lane counts (field test 1e:
        // setMidiNotes/moveClip/clipNotes {track: "Bass"} did not find the clip
        // on "Bass.1")
        if (ctx.edit != nullptr && cmd.isObject() && op != "renameTrack" && op != "createTrack" && op != "previewPlugin")
            if (auto t = cmd.getProperty ("track", {}), n = cmd.getProperty ("name", {}); (t.isInt() || t.isDouble()) && n.isString())
            {
                auto tracks = userTracks (*ctx.edit);
                const int idx = (int) t;

                if (idx >= 0 && idx < tracks.size() && findClipByName (*tracks[idx], n.toString()) == nullptr)
                    for (int j = 0; j < tracks.size(); ++j)
                        if (laneGroupOf (*tracks[j]) == tracks[idx] && findClipByName (*tracks[j], n.toString()) != nullptr)
                        {
                            if (cmd.getDynamicObject() == cmdIn.getDynamicObject())
                                cmd = cmdIn.clone();

                            cmd.getDynamicObject()->setProperty ("track", j);
                            break;
                        }
            }

        if (ctx.edit != nullptr && cmdIn.isObject())
            for (auto key : { "plugin", "from", "to", "after", "before" })
                if (auto v = cmdIn.getProperty (key, {}); v.isString())
                    if (auto id = moduleIdFor (*ctx.edit, v.toString()); id.isNotEmpty() && id != v.toString())
                    {
                        if (cmd.getDynamicObject() == cmdIn.getDynamicObject())
                            cmd = cmdIn.clone();

                        cmd.getDynamicObject()->setProperty (key, id);
                    }

        // Group names likewise (groups/submix)
        if (ctx.edit != nullptr && cmdIn.isObject())
            for (auto key : { "group", "from", "to", "after" })
                if (auto v = cmd.getProperty (key, {}); v.isString() && moduleIdFor (*ctx.edit, v.toString()).isEmpty())
                    if (auto id = groupIdFor (*ctx.edit, v.toString()); id.isNotEmpty() && id != v.toString())
                    {
                        if (cmd.getDynamicObject() == cmdIn.getDynamicObject())
                            cmd = cmdIn.clone();

                        cmd.getDynamicObject()->setProperty (key, id);
                    }

        // Track names as edge ends (connect/disconnect/setEdge): the name
        // becomes t<index>. A name that is also a module or group name is
        // ambiguous — an error naming both ids instead of a guess
        juce::String ambiguousNode;

        if (ctx.edit != nullptr && cmdIn.isObject() && (op == "connect" || op == "disconnect" || op == "setEdge"))
            for (auto key : { "from", "to" })
                if (auto v = cmdIn.getProperty (key, {}); v.isString() && ! v.toString().containsOnly ("-0123456789"))
                    if (auto idx = trackIndexFor (*ctx.edit, v.toString()); idx >= 0)
                    {
                        auto other = moduleIdFor (*ctx.edit, v.toString());

                        if (other.isEmpty())
                            other = groupIdFor (*ctx.edit, v.toString());

                        if (other == v.toString())   // an id like p3, not a name
                            continue;

                        if (other.isNotEmpty())
                        {
                            if (ambiguousNode.isEmpty())
                                ambiguousNode = "ambiguous name: " + v.toString() + " is track t" + juce::String (idx)
                                              + " and " + other + " - use the id";
                            continue;
                        }

                        if (cmd.getDynamicObject() == cmdIn.getDynamicObject())
                            cmd = cmdIn.clone();

                        cmd.getDynamicObject()->setProperty (key, "t" + juce::String (idx));
                    }

        // A reference song of the project as the source of an analysis op
        // ({reference, source?} → file, grid): ops/AnalysisSource.*
        juce::String referenceError;

        if (usesReferenceShorthand (op, cmd))
        {
            if (cmd.getDynamicObject() == cmdIn.getDynamicObject())
                cmd = cmdIn.clone();

            referenceError = resolveReferenceShorthand (ctx, op, cmd);
        }

        // Plugin sandbox: take over what the plugins in the host process
        // reported themselves (editor, modulation, new names) before the op —
        // otherwise the op would see a state up to 50 ms old (timer)
        if (ctx.edit != nullptr)
            syncSandboxedPlugins (*ctx.edit);

        rememberSettledNames();

        // Closing a plugin window after a change in the editor: then
        // the read-only op counts like a mutation (version, action, undo,
        // auto-branch); toggling here means closing
        const bool windowChange = def != nullptr && op == "pluginWindow" && ctx.edit != nullptr
                               && actionKindOf (ctx, op, cmd).isNotEmpty();

        if (windowChange && ! cmd.hasProperty ("open"))
        {
            if (cmd.getDynamicObject() == cmdIn.getDynamicObject())
                cmd = cmdIn.clone();

            cmd.getDynamicObject()->setProperty ("open", false);
        }

        const bool mutating = def != nullptr && (def->mutating || windowChange) && ! isSettingsRead (op, cmd);

        struct SongScope
        {
            DawdContext* c;
            SongScope (DawdContext* x) : c (x) { if (c != nullptr) ++c->songOpDepth; }
            ~SongScope() { if (c != nullptr && --c->songOpDepth == 0 && ! c->heldCommands.empty()) postHeldCommand (*c); }
        } songScope (mutating && holdsSong (op) ? &ctx : nullptr);

        if (def == nullptr)
        {
            // Unknown ops count as a mutation as before (not in the
            // read-only list) and land in the log. The hint names the two
            // ops an agent needs instead of guessing one (listTracks, help).
            ++ctx.stateVersion;
            result = resultObj (false, { { "error", "unknown op: " + op
                                                  + " - read the song (tracks, sections, modules) with state, "
                                                    "all op names with listOps" } });
        }
        else
        {
            // As before: the version counts up before the handler — even if
            // a guard aborts. Only read-only ops do not count.
            if (mutating)
                ++ctx.stateVersion;

            // Unregister level clients before every mutation — the op may delete tracks
            // or the edit, the measurer holds raw pointers
            if (mutating)
                clearMeters (ctx);

            // Guards in fixed order: existence (edit/tree), then recording.
            // The messages are part of the API — tests and UI depend on them.
            if (def->needsEdit && ctx.edit == nullptr)
                result = resultObj (false, { { "error", "no edit" } });
            else if (def->needsTree && ! ctx.tree)
                result = resultObj (false, { { "error", "no tree" } });
            else if (def->needsTreeAndEdit && (! ctx.tree || ctx.edit == nullptr))
                result = resultObj (false, { { "error", "no tree / no edit" } });
            else if (def->needsTreeOrEdit && ! ctx.tree && ctx.edit == nullptr)
                result = resultObj (false, { { "error", "no tree open" } });
            else if (def->blockWhileRecording && isRecording (ctx))
                result = resultObj (false, { { "error", "recording in progress" } });
            else if (unknownTrack.isNotEmpty())
                result = resultObj (false, { { "error", "no such track: " + unknownTrack } });
            else if (ambiguousNode.isNotEmpty())
                result = resultObj (false, { { "error", ambiguousNode } });
            else if (referenceError.isNotEmpty())
                result = resultObj (false, { { "error", referenceError } });
            else if (auto frozen = def->mutating ? frozenGuard (ctx, op, cmd) : juce::String(); frozen.isNotEmpty())
                result = resultObj (false, { { "error", frozen } });
            else
            {
                // The tree builds itself from the actions: a different kind than the
                // acted node = a child node first (treeSettings autoBranch)
                // Undo: remember the state before the op (before an auto-branch)
                auto kind = actionKindOf (ctx, op, cmd);   // before the handler (record changes it)
                auto focus = kind.isNotEmpty() && ctx.edit != nullptr ? focusOf (ctx, op, cmd) : juce::String();
                const bool mixEdit = isMixEdit (op, cmd);

                if (mixEdit && focus.startsWithChar ('t') && ctx.tree)
                {
                    auto* cur = ctx.tree->find (ctx.tree->current);
                    const bool soundNodeOfTrack = cur != nullptr && cur->isActed() && cur->focus == focus
                                               && cur->actions.getReference (0).kind == "process"
                                               && ! isArrangementEdit (cur->actions.getReference (0).op);

                    if (! soundNodeOfTrack)
                        focus = "song";
                }

                // Automation recording across an auto-branch: the branch loads
                // another edit, the pass would be lost with the old one. So the
                // pass ends first and books what it has in the current node (as
                // at stop); the new node plays on from the playhead with a new
                // pass, which records this op's change — the first fader value
                // lands as a curve in the node it creates.
                juce::var passRecorded;
                const te::Edit* passEdit = nullptr;
                double passPos = 0;
                HeldValues passHeld;

                if (ctx.autoRecPass && ctx.edit != nullptr && ctx.autoRecPass->edit == ctx.edit.get()
                    && ctx.edit->getTransport().isPlaying())
                {
                    juce::var dryErr;

                    if (autoBranchFor (ctx, op, kind, focus, mixEdit && focus == "song", dryErr, true) > 0)
                    {
                        passEdit = ctx.edit.get();
                        passPos = ctx.edit->getTransport().getPosition().inSeconds();
                        passHeld = automationHeld (*ctx.edit);
                        passRecorded = finishAutomationPass (ctx);   // books without branching
                    }
                }

                const bool undoable = mutating && ! ctx.oneUndoStep && isUndoableOp (op) && ! isListeningOnly (op, cmd) && canSnapshot (ctx);
                // A recording is one undo step from its start to its stop (kind: only the start has one)
                const bool recordStarts = op == "record" && kind.isNotEmpty() && ! ctx.oneUndoStep && canSnapshot (ctx);
                UndoSnap before;
                const int firstNewNode = ctx.tree ? ctx.tree->nextId : 0;
                const auto windowId = cmd.getProperty ("plugin", {}).toString();

                // The change in the editor is already in the plugin: for the before state
                // and the parent node, put back the state at opening; the new one
                // comes back in the handler (in a possibly new edit)
                if (windowChange)
                    beginPluginWindowChange (ctx, windowId);

                if (undoable || recordStarts)
                    before = takeSnapshot (ctx);

                // A control moved while playing (UI, OSC, Push 2, MIDI-Learn, Mackie) across an
                // auto-branch: the new node loads another edit, which stops playback — it
                // plays on from the playhead (like automation recording above), so the
                // moves can be captured afterwards (AutomationCapture.h)
                const te::Edit* editBeforeBranch = ctx.edit.get();
                const bool controlMove = isControlMove (op, cmd);
                const bool push2Playing = (controlMove || cmd.getProperty ("push2", {}).toString().startsWith ("push2:") || cmd.hasProperty ("midiLearn")
                                           || cmd.getProperty ("mcu", {}).toString().startsWith ("mcu:"))
                                          && ctx.edit != nullptr && ctx.edit->getTransport().isPlaying()
                                          && ! ctx.edit->getTransport().isRecording();
                const double push2Pos = push2Playing ? ctx.edit->getTransport().getPosition().inSeconds() : 0.0;
                const double playEnd = ctx.playEnd;   // loading the node can take it for a stop

                juce::var branchError;
                auto parent = ctx.tree ? ctx.tree->current : 0;
                auto autoNode = autoBranchFor (ctx, op, kind, focus, mixEdit && focus == "song", branchError);

                // (not when a running automation pass restarts below: one start only)
                if (push2Playing && passEdit == nullptr && ctx.edit != nullptr && ctx.edit.get() != editBeforeBranch
                    && ! ctx.edit->getTransport().isPlaying())
                {
                    auto& transport = ctx.edit->getTransport();
                    transport.setPosition (te::TimePosition::fromSeconds (push2Pos));
                    transport.play (false);
                    ctx.playEnd = playEnd;

                    if (playEnd >= 0)
                        ctx.playStop->startTimerHz (10);
                }

                if (passEdit != nullptr && ctx.edit != nullptr && ctx.edit.get() != passEdit && ctx.autoRecMode != "off")
                {
                    auto& transport = ctx.edit->getTransport();
                    startAutomationPass (ctx, passHeld);
                    transport.setPosition (te::TimePosition::fromSeconds (passPos));
                    transport.play (false);
                }

                if (autoNode > 0 && ctx.addressDepth == 0)
                    captureAdopt (ctx);

                if (autoNode < 0)
                    result = branchError;
                else
                {
                    // Notes about locked material per op (batch calls
                    // executeOp nested: the outer ones stay)
                    auto outerNotes = std::move (ctx.licenceNotes);
                    ctx.licenceNotes.clear();
                    takeNotedLimit();   // one from outside an op (loading, a timer)

                    {
                        CaptureMoveScope moveScope (ctx, controlMove && ctx.addressDepth == 0);
                        WriteStartScope writeStart (ctx, controlMove);
                        result = def->fn (ctx, cmd);
                    }

                    // A device outside is missing in a rendered file
                    static const juce::StringArray renders { "render", "renderStems", "renderBatch", "bounceNode" };

                    if (renders.contains (op) && ctx.edit != nullptr && (bool) result.getProperty ("ok", false))
                        if (auto note = externalMidiRenderNote (*ctx.edit); note.isNotEmpty())
                            if (auto* o = result.getDynamicObject())
                                o->setProperty ("externalMidiNote", note);

                    if (! ctx.licenceNotes.isEmpty())
                        if (auto* o = result.getDynamicObject())
                            o->setProperty ("licenceNote", ctx.licenceNotes.joinIntoString ("; "));

                    ctx.licenceNotes = std::move (outerNotes);

                    // The engine refused a clip, a track or a send at a limit: half
                    // an op is no result — back to the state before it
                    if (auto limit = takeNotedLimit(); limit != LimitKind::none)
                    {
                        const bool handlerOk = result.getProperty ("ok", false);
                        result = resultObj (false, { { "error", limitError (limit) } });

                        if (autoNode > 0)
                        {
                            // Goes below like after every failed op, which needs it empty
                            if (auto* n = ctx.tree->find (autoNode))
                                n->actions.clear();
                        }
                        else if (undoable)
                        {
                            ctx.edit->flushState();

                            // Nothing changed: no reload, playback goes on
                            if (handlerOk || ! ctx.edit->state.isEquivalentTo (before.edit))
                                if (auto err = restoreSnapshot (ctx, before); err.isNotEmpty())
                                    result.getDynamicObject()->setProperty ("warning", "the song could not be put back: " + err);
                        }
                    }
                }

                if (windowChange)
                    applyPluginWindowChange (ctx, windowId);   // handler did not run: do not lose the change

                // Fader after the chain: moves along if the op changed the chain
                if (mutating && ctx.edit != nullptr && (bool) result.getProperty ("ok", false))
                {
                    syncFaders (*ctx.edit);
                    syncLayers (*ctx.edit);        // level of an instrument layer behind its last module
                    pruneSidechains (*ctx.edit);   // source deleted: key gone
                    refreshAutoCrossfades (*ctx.edit);   // crossfades of the overlaps after load/move
                    syncClipLevels (*ctx.edit);   // level per MIDI clip behind the instrument

                    // Clip plugins: copies get their own id, curves follow the clip
                    if (syncClipChains (*ctx.edit))
                        saveCurrentEdit (ctx);
                }

                if (ctx.edit != nullptr)
                    checkRouting (*ctx.edit, op);   // tests only (UNIDAW_ROUTING_CHECK)

                // A track, an input or the MPE setting may have changed: who
                // hears the expression per note of a MIDI 2.0 keyboard
                if (! displayPoll && ctx.addressDepth == 0)
                    updateLiveExpression (ctx);

                // If the material shrinks back (chops from a whole
                // stem), the auto-section of this node falls away again
                // or shrinks (field test 2) — together with its action
                static const juce::StringArray shrinking { "deleteClip", "deleteTrack", "trimClip", "moveClip", "stretchClip", "warpClip", "loopClip" };

                if (mutating && ctx.edit != nullptr && ctx.tree && shrinking.contains (op) && (bool) result.getProperty ("ok", false))
                    if (auto* n = ctx.tree->find (ctx.tree->current))
                    {
                        juce::StringArray names;
                        juce::Array<int> ids;

                        for (auto& a : n->actions)
                            if (a.op == "addSection" && (bool) a.params.getProperty ("auto", false))
                            {
                                names.add (a.params.getProperty ("name", {}).toString());
                                ids.add (a.id);
                            }

                        if (auto back = retractAutoSection (*ctx.edit, names); back.isObject())
                        {
                            if ((bool) back.getProperty ("removed", false))
                                removeNodeAction (ctx, ids[names.indexOf (back.getProperty ("name", {}).toString())]);

                            saveCurrentEdit (ctx);

                            if (auto* o = result.getDynamicObject())
                                o->setProperty ((bool) back.getProperty ("removed", false) ? "autoSectionRemoved" : "autoSectionShrunk", back);
                        }
                    }

                if (autoNode > 0)
                {
                    if ((bool) result.getProperty ("ok", false))
                    {
                        auto info = new juce::DynamicObject();
                        info->setProperty ("node", autoNode);
                        info->setProperty ("parent", parent);
                        info->setProperty ("kind", kind);
                        info->setProperty ("label", ctx.tree->find (autoNode)->label);

                        if (auto* o = result.getDynamicObject())
                            o->setProperty ("autoNode", juce::var (info));
                    }
                    else
                    {
                        // Failed (before side effects): remove the empty
                        // child node again, back to the predecessor
                        auto del = new juce::DynamicObject();
                        del->setProperty ("node", autoNode);
                        opTreeDelete (ctx, juce::var (del));
                    }
                }

                if (passRecorded.size() > 0)
                    if (auto* o = result.getDynamicObject())
                        o->setProperty ("recorded", passRecorded);

                // New plugin instances (load, checkout, undo, auto-node,
                // addPlugin) and a module with new state without a graph
                // compute briefly so they report their real parameter names
                // (Surge XT, field test 1n P3)
                if (mutating && ctx.edit != nullptr)
                {
                    te::Plugin* touched = nullptr;

                    if (op == "loadPreset" || op == "setPluginFile")
                        if (auto* mt = findModuleTrack (*ctx.edit, cmd.getProperty ("plugin", {}).toString()))
                            touched = modulePlugin (*mt);

                    settleParameterNames (*ctx.edit, touched);
                }

                if ((bool) result.getProperty ("ok", false) && ctx.tree && kind.isNotEmpty())
                {
                    // Fine-tuning as an action, coalesced per module/track
                    static const juce::StringArray refine { "setParameter", "setModulation", "setCable", "loadPreset", "setPluginFile", "setControllerNames", "setLayer", "setWet", "setEdge", "trackMix", "groupMix", "mainMix", "pluginWindow" };

                    if (refine.contains (op))
                    {
                        auto params = new juce::DynamicObject();

                        for (auto key : { "plugin", "track", "from", "to", "group" })
                            if (cmd.hasProperty (key))
                                params->setProperty (key, cmd.getProperty (key, {}));

                        recordNodeAction (ctx, "process", op, juce::var (params), {}, true);
                    }

                    // Op on a module with an open window: its change
                    // is booked, does not count as an editor change at closing
                    if (op != "pluginWindow" && ctx.edit != nullptr)
                        for (auto id : { cmd.getProperty ("plugin", {}).toString(),
                                         cmd.getProperty ("param", {}).toString().upToFirstOccurrenceOf (".", false, false) })
                            if (id.isNotEmpty())
                                pluginWindowSettled (ctx, id);

                    // The node's first action sets its focus; a new
                    // track is only known after the op (index in the result)
                    if (auto* n = ctx.tree->find (ctx.tree->current); n != nullptr && n->focus.isEmpty() && focus.isNotEmpty())
                    {
                        auto f = focus;

                        if (f == "new")
                        {
                            auto idx = result.getProperty ("laneOf", result.getProperty ("index", result.getProperty ("track", -1)));
                            f = (int) idx >= 0 ? trackFocus (*ctx.edit, (int) idx) : juce::String();
                        }

                        n->focus = f;

                        // Auto-node of a new track: label with its name
                        if (focus == "new" && n->autoCreated && f.isNotEmpty())
                        {
                            n->label = focusLabel (ctx, op, f);

                            if (auto an = result.getProperty ("autoNode", {}); an.isObject())
                                an.getDynamicObject()->setProperty ("label", n->label);
                        }

                        ctx.tree->save();
                    }
                }

                // A record stop with incomplete takes is an error, but its takes are in the song
                if ((bool) result.getProperty ("ok", false) || (op == "record" && result.hasProperty ("lost")))
                {
                    // Before the undo state after the op: redo brings it back
                    if (mutating && ctx.edit != nullptr && changesSong (op, cmd))
                        renewSongVersion (*ctx.edit);

                    if (recordStarts)
                        beginRecordUndo (ctx, before, autoNode);

                    // Takes collected, or the monitor switch ended the recording
                    if (op == "record" || op == "monitor")
                        if (auto step = takeRecordUndo (ctx))
                        {
                            if (ctx.chatTurn > 0)
                            {
                                step->chatTurn = ctx.chatTurn;
                                ctx.agentChanges[ctx.chatTurn].add (chatChange (ctx, step->op, cmdIn, cmd, result));
                            }

                            pushUndo (ctx, std::move (*step));
                        }

                    // undoDelete that removed an empty auto-node is
                    // itself an undo — no step of its own
                    if (undoable && canSnapshot (ctx) && ! result.hasProperty ("removedNode"))
                    {
                        UndoStep step;
                        step.op = op;
                        step.before = before;
                        step.after = takeSnapshot (ctx);
                        step.mergeKey = cmd.getProperty ("osc", {}).toString();   // OSC fader: one gesture, one step

                        // Push 2 encoder: one gesture, one step (buttons carry "button")
                        if (auto p2 = cmd.getProperty ("push2", {}).toString(); p2.startsWith ("push2:"))
                            step.mergeKey = p2;

                        // MIDI-Learn knob: one gesture, one step
                        if (cmd.hasProperty ("midiLearn"))
                            step.mergeKey = cmd.getProperty ("midiLearn", {}).toString();

                        // Mackie fader or V-Pot: one gesture, one step (buttons carry "button")
                        if (auto mcu = cmd.getProperty ("mcu", {}).toString(); mcu.startsWith ("mcu:"))
                            step.mergeKey = mcu;

                        // Control of a device view: one drag, one step ("ui:<n>"); arrow keys by time
                        if (auto ui = cmd.getProperty ("gesture", {}).toString(); ui.isNotEmpty())
                            step.mergeKey = "gesture:" + ui;

                        if (autoNode > 0)
                            if (auto* n = ctx.tree->find (autoNode))
                                step.createdNode = *n;

                        // bounceNode creates its node itself (base = the bounce)
                        if (op == "bounceNode")
                            if (auto* n = ctx.tree->find ((int) result.getProperty ("node", 0)))
                            {
                                step.createdNode = *n;
                                step.createdBase = step.after.edit;
                            }

                        // applyRecipe branches itself (base = the state before)
                        if (op == "applyRecipe" && (bool) result.getProperty ("branched", false))
                            if (auto* n = ctx.tree->find ((int) result.getProperty ("node", 0)); n != nullptr && n->id >= firstNewNode)
                                step.createdNode = *n;

                        // Op of the chat agent: one change of its chat step
                        if (ctx.chatTurn > 0)
                        {
                            step.chatTurn = ctx.chatTurn;
                            ctx.agentChanges[ctx.chatTurn].add (chatChange (ctx, op, cmdIn, cmd, result));
                        }

                        // Hints: a song change; one of the user waits for the quiet
                        goalHintsChange (ctx, ctx.chatTurn > 0 ? juce::var() : chatChange (ctx, op, cmdIn, cmd, result));

                        pushUndo (ctx, std::move (step));
                    }

                    if (clearsUndo (op))
                        clearUndo (ctx);
                }
            }

            // Crash protection: successful mutations land batched on
            // disk, the session file follows the open project.
            // play does not change the edit: no saving (otherwise per play
            // 50-100 ms message thread shortly after the start, plugin states)
            if (mutating && op != "play" && ! isListeningOnly (op, cmd) && (bool) result.getProperty ("ok", false))
            {
                if (ctx.tree && (changesSong (op, cmd) || op == "undo" || op == "redo" || op == "agentUndo"))
                    ctx.tree->unsaved = true;

                scheduleAutosave (ctx);
            }

            // The song cannot be saved: say it with every change, before work is lost
            if (mutating && ctx.tree)
                if (auto why = notSaved (*ctx.tree); why.isNotEmpty())
                    if (auto* o = result.getDynamicObject())
                        o->setProperty ("notSaved", why);

            updateSessionFile (ctx);

            // MTC rate and MTC chase live in the edit: a new one (branch, checkout,
            // undo, project) gets them before the next play turns the chase off
            if (ctx.addressDepth == 0)
            {
                midiSyncApply (ctx);
                midiChaseApply (ctx);

                if ((op == "play" || op == "record") && (bool) result.getProperty ("ok", false))
                    linkTransportChanged (ctx, cmd);

                linkApply (ctx);   // the tempo of the song may have changed

                // Not inside another op: its edit may still change
                if (ctx.songOpDepth == (songScope.c != nullptr ? 1 : 0))
                    captureSync (ctx, mutating && op != "play" && ! isControlMove (op, cmd));
            }
        }

        // Guided steps: the op (or the state after it) may finish the
        // current step — whoever ran it; the reply carries the new step.
        // position (the UI polls it) also sees a transport that stopped by itself
        if (guideAfterOp (ctx, op, cmd, (bool) result.getProperty ("ok", false)) || (op == "position" && ctx.guide.isObject()))
            if (auto* o = result.getDynamicObject())
                o->setProperty ("guide", guideView (ctx));

        // Every response carries the version — the UI compares it with the state
        // it rendered itself and shows the refresh button on a mismatch.
        if (auto* o = result.getDynamicObject())
            o->setProperty ("version", ctx.stateVersion);

        if (ctx.addressDepth == 0)
            noteForAgentSend (ctx);

        // Do not log display polls (playhead, input levels) — otherwise
        // events.jsonl grows by ~10 entries/s
        // not batch: its commands are in the log one by one
        // jobStatus {wait} polls every 100 ms (main.cpp, waitPoll): only the
        // last response counts, with wait as sent
        if (op == "jobStatus" && cmd.hasProperty ("waitPoll"))
        {
            if ((bool) result.getProperty ("ok", false) && result.getProperty ("status", {}).toString() == "running"
                && ! (bool) cmd.getProperty ("waitLast", false))
                return result;

            auto logged = cmd.clone();
            logged.getDynamicObject()->setProperty ("wait", cmd.getProperty ("waitPoll", {}));
            logged.getDynamicObject()->removeProperty ("waitPoll");
            logged.getDynamicObject()->removeProperty ("waitLast");
            appendEvent (ctx, op, logged, result);
            return result;
        }

        // The UI reads state and routing after every change: the log keeps that
        // they ran, not the whole song again (an error stays)
        if ((op == "state" || op == "routing") && (bool) result.getProperty ("ok", false))
        {
            appendEvent (ctx, op, cmd, resultObj (true, { { "version", ctx.stateVersion } }));
            return result;
        }

        if (op != "position" && op != "inputLevel" && op != "levels" && op != "liveAnalyzer" && op != "batch")
            appendEvent (ctx, op, cmd, result);

        return result;
    }
}
