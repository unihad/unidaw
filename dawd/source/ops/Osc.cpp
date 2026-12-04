#include "Ops.h"
#include "../Osc.h"

// OSC remote control (family session): oscSettings {enabled?, port?, address?}
// — like audioSettings a settings op without edit, without node action and
// without undo; saved in osc.json in the --config folder. Receiving, addresses
// and mapping to the ops: Osc.{h,cpp}.
namespace dawd
{
    juce::var opOscSettings (DawdContext& ctx, const juce::var& cmd)
    {
        return oscSettings (ctx, cmd);
    }
}
