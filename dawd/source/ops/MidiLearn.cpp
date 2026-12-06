#include "Ops.h"
#include "../MidiLearn.h"

// MIDI-Learn (family session): midiLearn {learn?, map?, unmap?} — assigns
// controller CCs to automation targets of the song. No node action, no
// undo; the assignments live in <project>/midi-learn.json. Ports, values
// and threads: MidiLearn.{h,cpp}.
namespace dawd
{
    juce::var opMidiLearn (DawdContext& ctx, const juce::var& cmd)
    {
        return midiLearnSettings (ctx, cmd);
    }
}
