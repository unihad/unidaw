#pragma once

#include "Dawd.h"

// MIDI-Learn: a control change (CC) of a MIDI controller moves an automation
// target — track/group volume and pan, the wet of a module, a plugin
// parameter (ids as in Automation.h). The assignments belong to the song:
// <project>/midi-learn.json, not per node, no undo, no node action (decision
// 2026-12-05-midi-learn-je-song). A CC value becomes the op the UI sends
// for that control (trackMix, groupMix, setWet, setParameter) and runs
// through executeOp on the message thread, like OSC and Push 2: auto-branch,
// undo (one gesture = one step), automation recording — while
// automationRecord is armed and the song plays, a CC move becomes a curve.
//
// Ports: while learning or while the open song has assignments, unidaw
// listens on every MIDI input it may use (a test instance only the Midi
// Through loopback), except the port of the Push 2 control. Look every 2 s
// for plugged in/out. Details: ARCHITECTURE.md, section MIDI-Learn.
namespace dawd
{
    void midiLearnStartup (DawdContext&);
    void midiLearnShutdown();

    // midiLearn {learn?, map?, unmap?}: arm learning for a target (the next
    // CC is assigned to it), assign directly, remove; without them only read.
    juce::var midiLearnSettings (DawdContext&, const juce::var& cmd);

    // Waiting for a CC to learn (guided steps: state midiLearning)
    bool midiLearnLearning();

    // Assignments of the open song for the state ([] without project)
    juce::var midiLearnMappings (DawdContext&);
}
