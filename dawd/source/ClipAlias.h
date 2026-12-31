#pragma once

#include "Dawd.h"

#include <vector>

// Linked copies of a clip (clip aliases, decision
// 2026-12-25-linked-clip-copies.md). Clips with the same value in the clip
// property dawdAlias share what sounds in them: MIDI notes, controllers,
// transpose and level, audio gain, fades, reverse, transpose, stretch, warp,
// loop, clip FX and pitch correction. Each clip keeps its own place: name,
// start, trimmed edges, mute, colour, crossfade, live chain (ClipChain.h).
//
// Every op that changes the content makes an AliasEdit before the change and
// calls apply() after it, before autoSection and the save: the other clips
// get the content, in the same undo step. A cut (splitClip, section ops)
// takes the clip out of the link, because a piece no longer has the content.
namespace dawd
{
    // The other clips linked with this one, over all user tracks and lanes
    juce::Array<te::Clip*> linkedClips (te::Clip&);

    // Link id for state: only while at least two clips carry it, else ""
    juce::String aliasIdOf (te::Clip&);

    // A copy of the clip made from now on is linked with it (the id travels with the state)
    void linkCopiesOf (te::Clip&);
    void unlinkClip (te::Clip&);

    // Keep the first clip of each link: the others follow through apply()
    void dropLinkedTargets (juce::Array<te::MidiClip*>&);

    class AliasEdit
    {
    public:
        explicit AliasEdit (te::Clip& edited);

        // Name of a linked clip that shows another part than the edited one, or ""
        juce::String differentWindow() const;

        // After the change: content into the linked clips. A clip that showed
        // the same part as the edited one follows its new length (never into
        // the next clip), one trimmed differently keeps showing its part.
        // Returns their names.
        juce::StringArray apply();

        // After a trim to the left past the start of the material, which moved
        // the content inside the edited clip: the others stay where they
        // sound. midiShift = beats the notes moved by.
        void applyTrim (double midiShift);

    private:
        struct Window
        {
            te::Clip* clip = nullptr;
            juce::String name, mapping;
            double start = 0, length = 0, offset = 0, lengthBeats = 0, offsetBeats = 0;
            double from = 0, to = 0;     // audio: seconds of the file
            bool looping = false, reversed = false;
        };

        static Window windowOf (te::Clip&);
        bool sameWindow (const Window&) const;
        juce::StringArray write (bool trim, double shift);

        te::Clip& edited;
        Window before;
        std::vector<Window> others;
    };

    // "linked": [names] into a result, nothing without linked clips
    void addLinked (juce::var& result, const juce::StringArray& names);
}
