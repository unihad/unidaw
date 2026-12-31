#include "Ops.h"
#include "../Link.h"

// Ableton Link (family session): abletonLink {enabled?, startStop?, lead?,
// tempo?, test?} — a setting of this computer like midiSync: no node action,
// no undo; saved in link.json in the --config folder. Session, audio thread
// and test app: Link.{h,cpp}.
namespace dawd
{
    juce::var opAbletonLink (DawdContext& ctx, const juce::var& cmd)
    {
        return linkSettings (ctx, cmd);
    }
}
