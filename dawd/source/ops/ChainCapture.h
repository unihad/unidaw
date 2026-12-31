#pragma once

#include "Ops.h"
#include "../EngineHelpers.h"

#include <functional>
#include <limits>
#include <map>

// Modules of the loaded edit as op steps with placeholders ($track, $p1,
// $recipe) — what saveRecipe and saveTrackPreset store, and the way to play
// one such step again (ops/Recipes.cpp).
namespace dawd
{
    struct CaptureSpec
    {
        juce::StringArray modules, masters;   // masters: those of `modules` in the master chain
        juce::var routing;                    // routingState (edit, true)
        std::function<bool (const juce::String& tid, const juce::String& module)> ownedBy;   // only this track feeds it
        juce::File stateDir;                  // <ref>.dawdpreset per module
        juce::String title;
        te::MarkerClip* section = nullptr;    // automation only from this section

        // Track preset: only this track ("t<i>") may appear, its fader and
        // automation always come along; materialStart = its first clip (s)
        juce::String onlyTrack;
        double materialStart = std::numeric_limits<double>::max();
    };

    struct ChainCapture
    {
        juce::Array<juce::var> modules, steps, edges;
        juce::StringArray warnings, trackIds;   // trackIds: "t<i>" in order of $track, $track2 …
        std::map<juce::String, juce::String> refs;   // p3 -> $p1, t0 -> $track
        te::MarkerClip* section = nullptr;      // beats of the automation count from its start
    };

    // Error text or ""
    juce::String captureChain (te::Edit&, const CaptureSpec&, ChainCapture&);

    // Modules a node reaches over normal edges (also sends), without Main and the master chain
    juce::StringArray reachableModules (te::Edit&, const juce::var& routing, const juce::String& from);

    // Section containing t: the last one that begins at or before t
    // (before the first: the first); nullptr without sections
    te::MarkerClip* sectionUnder (te::Edit&, double t);

    // Placeholders and their values, longest first ($p12 before $p1)
    using Bindings = std::vector<std::pair<juce::String, juce::var>>;
    void bindValue (Bindings&, const juce::String& key, const juce::var& value);

    // Run one captured step: placeholders filled in, automation beats from
    // targetStart (s), the new id bound. The reply of the op
    juce::var playStep (DawdContext&, const juce::var& step, Bindings&, double targetStart);
}
