#pragma once

#include <tracktion_engine/tracktion_engine.h>

namespace te = tracktion;

// Limits of the engine for one song (te::EditLimits). At a limit the engine
// refuses a clip, a track or a plugin and goes on. Whoever sees the refusal
// notes it here; executeOp then takes back the whole op and answers with the
// limit instead of ok (docs/decisions/2026-12-28-engine-limits-are-errors.md).
// Message thread only.
namespace dawd
{
    enum class LimitKind { none, clips, tracks, plugins };

    te::EditLimits editLimits();

    void noteLimit (LimitKind);
    LimitKind takeNotedLimit();   // the last refusal, and forget it
    juce::String limitError (LimitKind);

    // Room for this many more tracks (lanes and modules count too)
    bool roomForTracks (te::Edit&, int count);
}
