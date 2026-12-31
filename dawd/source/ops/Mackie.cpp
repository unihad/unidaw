#include "Ops.h"
#include "../Mackie.h"

// Mackie Control (family session): mackie {input?, output?, extenders?, xt?, mode?, track?} — like push2 a
// settings op without edit, without node action and without undo; the engine
// keeps the ports in Settings.xml of the --config folder. Profile, mapping and
// echo filter: Mackie.{h,cpp}.
namespace dawd
{
    juce::var opMackie (DawdContext& ctx, const juce::var& cmd)
    {
        return mackieSettings (ctx, cmd);
    }
}
