#pragma once

#include "Dawd.h"

// Plugins whose sound differs on every render (2026-10-27,
// B). So far only
// Surge XT: start phases, drift, noise and random modulation come from a
// random source with a clock seed, without an interface for a fixed seed. The
// knowledge about Surge lives only here.
namespace dawd
{
    // Random sources in the current sound (English keywords, e.g.
    // "random start phase (A Osc 1, Retrigger off)"); empty = none known
    // or another plugin. Reads the patch XML from the plugin state.
    juce::StringArray pluginRandomSources (te::Plugin&);

    // Hint "renders vary" for tuneSound/matchSound or ""
    juce::String rendersVaryHint (te::Plugin&);
}
