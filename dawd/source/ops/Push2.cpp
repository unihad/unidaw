#include "Ops.h"
#include "../Push2.h"

// Push 2 controller (family session): push2 {enabled?, port?, track?, display?} — like
// oscSettings a settings op without edit, without node action and without
// undo; saved in push2.json in the --config folder. Ports, mapping and
// LEDs: Push2.{h,cpp}; display: Push2Display.{h,cpp}.
namespace dawd
{
    juce::var opPush2 (DawdContext& ctx, const juce::var& cmd)
    {
        return push2Settings (ctx, cmd);
    }
}
