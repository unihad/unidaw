#pragma once

#include "Dawd.h"

namespace dawd
{
    // An op description: name, family, whether it increments stateVersion,
    // which guards apply before the handler, and the handler itself.
    struct OpDef
    {
        const char* name;
        const char* kind;              // Family: session | tree | section | media | processing | recipes | view
        bool mutating;                 // true = increments stateVersion and is logged
        bool needsEdit;                // Guard: "no edit"
        bool needsTree;                // Guard: "no tree"
        bool needsTreeAndEdit;         // Guard: "no tree / no edit"
        bool needsTreeOrEdit;          // Guard: "no tree open"
        bool blockWhileRecording;      // Guard: "recording in progress"
        juce::var (*fn) (DawdContext&, const juce::var&);
    };

    const std::vector<OpDef>& opTable();
    const OpDef* findOp (const juce::String& name);

    // Common entry for all commands: check guards, count, log.
    juce::var executeOp (DawdContext& ctx, const juce::String& op, const juce::var& cmd);
}
