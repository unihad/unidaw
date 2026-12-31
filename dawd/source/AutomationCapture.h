#pragma once

#include "Dawd.h"

// Capture automation: while the song plays with automation recording off,
// unidaw remembers how the user moves controls (fader, pan, wet, edge level,
// plugin knob). captureAutomation (ops/Automation.cpp) turns the moves of the
// last pass into curves afterwards — the same result as if recording had been
// on: from the first move of a control until stop, a loop overwrites itself.
// Only in memory. Loading another state (undo, another node, another project)
// forgets the moves; an auto-branch keeps them, the ids in its copy are the same.
namespace dawd
{
    // Op that sets the value of a control: its change counts as a move, and
    // playback goes on when it opens a node of its own
    bool isControlMove (const juce::String& op, const juce::var& cmd);

    // After every op and 20 times a second while playing: starts and ends the
    // pass with the transport. reattach: the op may have replaced plugins
    void captureSync (DawdContext& ctx, bool reattach = false);

    // The auto-branch loaded a copy of the edit: the moves go along
    void captureAdopt (DawdContext& ctx);

    // play (stop or restart): the running pass ends at the playhead
    void captureEndPass (DawdContext& ctx);

    // Number of controls whose moves can be captured
    int captureCount (DawdContext& ctx);

    // Changes of parameters in this scope are moves of the user
    struct CaptureMoveScope
    {
        CaptureMoveScope (DawdContext& ctx, bool active);
        ~CaptureMoveScope();

        std::shared_ptr<AutomationCapture> capture;
    };

    // Writes the moves into the curves of the edit and forgets them:
    // the ids of the targets with a new curve; lost = controls that are gone
    juce::StringArray captureWrite (DawdContext& ctx, int& lost);
}
