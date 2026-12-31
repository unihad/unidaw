#pragma once

#include <vector>

// Where to cut a recording into slices for the sampler (op sliceSample):
// at the hits, where the pitch changes, or at given times (beats). Times in
// seconds from the start of the audio handed in; no engine, no JUCE types.
namespace dawd::slicing
{
    struct Slice
    {
        double start = 0.0, end = 0.0;
        int pitch = -1;   // MIDI note of the slice (byPitch), -1 = none
    };

    // One slice per hit. sensitivity 0..1: how small a rise of the level counts
    // as a hit and how far below the loudest it may lie (0 = only strong ones). More than
    // maxSlices: the strongest stay, dropped counts the others.
    std::vector<Slice> byOnsets (const std::vector<float>& mono, double rate, double sensitivity, int maxSlices, int& dropped);

    // One slice per note of a single voice: a new one starts where the pitch
    // moves by more than half a semitone and stays there, or comes back after
    // a gap. mono16k: the same audio at 16 kHz for the pitch tracker.
    std::vector<Slice> byPitch (const std::vector<float>& mono, double rate, const std::vector<float>& mono16k);

    // Slices between the given times (ascending); what lies before the first
    // one is a slice of its own if it sounds
    std::vector<Slice> atTimes (const std::vector<float>& mono, double rate, const std::vector<double>& times);
}
