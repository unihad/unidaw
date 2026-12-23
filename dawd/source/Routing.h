#pragma once

#include "Dawd.h"

// Routing matrix: tracks (sources) run freely through plugin modules to main.
// A module is exactly one plugin on its own hidden bus track;
// edges are data in the edit (every tree node has its own routing):
//
//   X -> pN    = AuxSend (bus N, gain = level of the edge) at the end of the
//                chain of X; the module pN is [AuxReturn bus N][Rack(plugin),
//                dry/wet]. Send and return carry MIDI along.
//   X -> main  = AuxSend on bus 0; the main track [AuxReturn bus 0] goes
//                to the master
//   X -> tI    = AuxSend on the input bus of the track (dawdInBus); the
//                track carries [AuxReturn bus] at its start, the signal
//                runs with its clips through fader and chain
//   output     = every track and every module sends its track output into
//                the void track (volume -inf, not muted — a mute at the
//                target also silences the sends of the sources)
//
// Type rules: MIDI signal only into midiFx/instrument and MIDI tracks, audio
// only into audioFx, audio tracks and main; an instrument turns MIDI into
// audio. No loops.
namespace dawd
{
    class FeedbackReturnPlugin;

    // Tracks with a dawd role (module bus, void) are not material — all
    // track indices of the API count only the user tracks.
    bool isRoutingTrack (const te::AudioTrack&);
    juce::Array<te::AudioTrack*> userTracks (te::Edit&);

    // New user track at the end (audio, attached to main).
    te::AudioTrack* appendUserTrack (te::Edit&);

    // Freeze (ops/Freeze.cpp): the rendered audio of a track lies on a
    // hidden track (role "freeze") that runs into its group track like a
    // lane — mute and solo of the track apply to it too. clipTracks:
    // user tracks and freeze tracks (the section ops cut both).
    te::AudioTrack* freezeTrackOf (te::Edit&, const te::AudioTrack& group);
    te::AudioTrack* addFreezeTrack (te::Edit&, te::AudioTrack& group);
    juce::Array<te::AudioTrack*> clipTracks (te::Edit&);

    // Own chain of a track (simple view like routing.chains): modules in
    // order; complex collects what deviates from that (branching, send
    // behind a module before the last one, feedback, level != 100 %), sends
    // the outputs of the track other than the first module. Sends behind the
    // last module are post-fader sends (routing.chains postSends; targets
    // in postSends, if given).
    juce::StringArray ownChainOf (te::Edit&, const juce::String& trackId, juce::StringArray& complex,
                                  juce::StringArray& sends, juce::StringArray* postSends = nullptr);

    // Group track of a lane (its output target, if that is a user track),
    // else nullptr — a group runs into the void track, not into a lane
    // group.
    te::AudioTrack* laneGroupOf (const te::AudioTrack&);

    // Track type lives on the track (dawdType); old edits without the field: "has synth".
    bool isMidiTrack (const te::AudioTrack&);

    // Set the type; edges that no longer fit afterwards are dropped (a
    // MIDI track cannot go to main or into an audio effect).
    void setTrackType (te::Edit&, te::AudioTrack&, bool midi);

    // Create the void track and migrate old edits (plugins on tracks ->
    // module chain, 4OSC on MIDI tracks -> instrument module, lane synths
    // out). Idempotent — runs on every load.
    void ensureRouting (te::Edit&);

    // Module classes
    bool isValidPluginClass (const juce::String&);
    juce::String classInput (const juce::String& cls);   // midi | audio
    juce::String classOutput (const juce::String& cls);  // midi | audio

    // Node in the routing graph: "t<i>" (user track, no lane), "p<N>"
    // (module), "g<N>" (group), "main". error is set if the id does not
    // resolve. A track takes its own signal type as input (in = out).
    struct RouteNode
    {
        juce::String id, kind, in, out, cls, error;
        te::AudioTrack* track = nullptr;
    };

    RouteNode findRouteNode (te::Edit&, const juce::String& id);
    juce::String trackNodeId (te::Edit&, const te::AudioTrack&);

    // Targets of a node (ids), order: modules by bus, then main.
    juce::StringArray targetsOf (te::Edit&, const RouteNode&);

    // The fader that makes a track louder/quieter: at the last module of its
    // own chain (after the effects, before the sum). Without an own chain,
    // with branches or a shared instrument: for audio tracks their own, for
    // MIDI tracks the one at the output of their instrument — across
    // MIDI effects, the first instrument in the routing. nullptr:
    // MIDI track without instrument. sharedWith: other nodes that feed the
    // same instrument; instrumentId: the instrument (even if the fader
    // sits further back).
    te::AudioTrack* faderTrackOf (te::Edit&, te::AudioTrack& track, juce::StringArray* sharedWith = nullptr,
                                  juce::String* instrumentId = nullptr);
    juce::String faderIdOf (te::Edit&, te::AudioTrack& fader);   // "p3" or "t0"

    // If the fader location moves (chain changed, old projects with the
    // fader before the chain), level, pan and their automation move along.
    // After every mutating op and on load.
    void syncFaders (te::Edit&);

    // Reason why from -> to is not possible ("" = allowed). The texts are
    // API contract (UI tooltip, tests).
    juce::String edgeError (te::Edit&, const RouteNode& from, const RouteNode& to);
    // Track as target (X -> t<i>): the track gets an input bus (AuxReturn at
    // the start, before fader and chain) on the first edge into it. A frozen
    // track takes no input ("" = free).
    void ensureTrackInput (te::Edit&, te::AudioTrack& track);
    juce::String trackInputError (te::Edit&, const RouteNode& to);

    // Create/remove an edge, set the level (linear 0..1) — returns:
    // error text or "".
    // asSend marks the edge as a send (simple mode: track -> bus, not
    // part of the chain)
    juce::String connectNodes (te::Edit&, const juce::String& from, const juce::String& to, double level = 1.0,
                               bool asSend = false);
    bool isSendEdge (te::Edit&, const juce::String& from, const juce::String& to);
    juce::String disconnectNodes (te::Edit&, const juce::String& from, const juce::String& to);
    juce::String setEdgeLevel (te::Edit&, const juce::String& from, const juce::String& to, double level);
    double edgeLevel (te::Edit&, const juce::String& from, const juce::String& to);

    // Feedback edges (Feedback.h): audio from `from` goes back delayed (>= one
    // block) into the module `to` — also into itself and against the
    // direction of the graph; level 0..1 with soft clip. They do not count
    // for the loop check of the normal edges.
    juce::String connectFeedback (te::Edit&, const juce::String& from, const juce::String& to,
                                  double level, double delayMs);
    juce::String disconnectFeedback (te::Edit&, const juce::String& from, const juce::String& to);
    juce::String setFeedback (te::Edit&, const juce::String& from, const juce::String& to,
                              const juce::var& level, const juce::var& delayMs);

    // Reason why from -> to cannot be a feedback edge ("" = possible).
    juce::String feedbackError (te::Edit&, const RouteNode& from, const RouteNode& to);

    // Build a module from a plugin state (unwired) — id "p<N>".
    juce::String addPluginModule (te::Edit&, const juce::ValueTree& pluginState, const juce::String& cls);
    te::AudioTrack* findModuleTrack (te::Edit&, const juce::String& id);   // id "p3" or name of the module

    // Name of a module (field test 1d: three "x42-dpl" could only be told
    // apart by p9, p10, p11). Empty = no name, the module is called like its
    // plugin. A name works everywhere as an address instead of the id.
    juce::String moduleLabel (te::AudioTrack& moduleTrack);
    juce::String checkModuleLabel (te::Edit&, const juce::String& id, const juce::String& label);   // error text or ""
    void setModuleLabel (te::AudioTrack& moduleTrack, const juce::String& label);
    juce::String moduleIdFor (te::Edit&, const juce::String& idOrLabel);   // "p3" or "" 

    // Master chain (addPlugin at: master): mark modules; mainEntry is
    // the input of the chain (first master module before main) or "main" —
    // new tracks and instruments run there instead of past the chain
    void markMasterModule (te::Edit&, const juce::String& id);
    bool isMasterModule (te::Edit&, const juce::String& id);
    juce::StringArray masterModules (te::Edit&);
    juce::String mainEntry (te::Edit&);
    te::Plugin* modulePlugin (te::AudioTrack& moduleTrack);   // the plugin in the rack

    // Dry/wet of the module (one knob: wet = share through the plugin); MIDI
    // effects have none
    double moduleWet (te::AudioTrack& moduleTrack);
    juce::String setModuleWet (te::Edit&, const juce::String& id, double wet);
    bool removePluginModule (te::Edit&, const juce::String& id);

    // Linked instances (simple mode): same settings, own signal.
    // linkPluginModule copies the plugin with its state into a new module
    // of the same link group (id of the group = id of the first module).
    juce::String moduleLink (te::AudioTrack& moduleTrack);
    juce::String linkPluginModule (te::Edit&, const juce::String& sourceId);
    juce::Array<te::AudioTrack*> linkedModules (te::Edit&, const juce::String& id);  // without id itself

    // Chain of a track (simple mode): track -> plugins[0] -> ... -> main.
    // Replaces the previous chain; modules of the new chain must not have
    // inputs from outside (shared -> link). An error rolls back.
    // Returns: error text or "".
    juce::String setTrackChain (te::Edit&, int track, const juce::StringArray& plugins);
    juce::String setNodeChain (te::Edit&, const juce::String& trackOrGroupId, const juce::StringArray& plugins);

    // Groups (submix, ops/Groups.cpp): a group bus "g<N>" is a node of the
    // matrix like main — hidden track [AuxReturn bus N] with fader, role
    // "group", solo-isolated, name as address like for modules — and
    // continues via edges (own chain, main). A member is whoever's path to
    // main runs through the group: no second data store.
    juce::String addGroupBus (te::Edit&, const juce::String& name);   // "g<N>" or ""
    te::AudioTrack* findGroupTrack (te::Edit&, const juce::String& idOrName);
    juce::String groupIdFor (te::Edit&, const juce::String& idOrName);   // "g3" or ""
    juce::StringArray groupIds (te::Edit&);
    bool removeGroupBus (te::Edit&, const juce::String& id);   // only the bus with the edges into it

    // The fader of a group: at the last module of its own chain, else
    // the group bus (like faderTrackOf for tracks)
    te::AudioTrack* groupFaderOf (te::Edit&, te::AudioTrack& groupTrack);

    // Paths of a node to the end (main, master chain, group) over normal
    // edges without sends: visited nodes, the end edges and the groups
    // below them (the innermost — behind a group it does not go
    // further)
    struct GroupPath
    {
        juce::StringArray nodes, groups;
        std::vector<std::pair<juce::String, juce::String>> exits;
    };

    GroupPath groupPathOf (te::Edit&, const juce::String& nodeId);

    // Track indices (without lanes) whose path runs into the group; nested:
    // also via groups that run into it
    juce::Array<int> groupMembers (te::Edit&, const juce::String& id, bool nested);

    // For the automation (Automation.cpp): the engine plugins behind
    // modules and edges. nullptr if they do not exist.
    juce::StringArray moduleIds (te::Edit&);                                  // "p<N>", by N
    te::AudioTrack* mainBusTrack (te::Edit&);                                 // main (sum), nullptr without routing
    std::vector<std::pair<juce::String, juce::String>> routingEdges (te::Edit&);  // normal edges
    std::vector<std::pair<juce::String, juce::String>> routingFeedbackEdges (te::Edit&);
    te::RackInstance* moduleRackOf (te::AudioTrack& moduleTrack);
    te::AuxSendPlugin* edgeSend (te::Edit&, const juce::String& from, const juce::String& to);
    FeedbackReturnPlugin* feedbackReturn (te::Edit&, const juce::String& from, const juce::String& to);

    // Read view: nodes, edges and the matrix (per output all inputs with
    // connected and reason) — the UI renders it without knowing the rules.
    // compact: without the cell matrix (reasons per cell for the UI) — for agents;
    // reasons (only with compact): the same reasons grouped per source
    // [{from, allowed, blocked: {reason: [ids]}, feedback: {..}, sidechain: {..}}]
    juce::var routingState (te::Edit&, bool compact = false, bool reasons = false);
}
