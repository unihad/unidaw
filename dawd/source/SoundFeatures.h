#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <vector>

// Measured sound features of a sample — what CLAP can only do vaguely
// (punch, vibrato) and what an agent needs to give reasons. ("Metallic"
// CLAP can do itself; a measured ringing in the tail was not related to it
// in the test and was dropped again.) Pure signal processing on JUCE;
// input mono at 48 kHz (the same data as for CLAP), at most the
// first 30 s.
namespace dawd::sound
{
    struct Features
    {
        double duration = 0.0;       // whole file, seconds
        bool oneShot = true;         // short or one hit (no loop)
        double attackMs = 0.0;       // 10 % -> 90 % of the peak
        double punchDb = 0.0;        // Power of the first 50 ms against 50–300 ms after the onset (from 0.1 s length)
        double low = 0.0;            // Share of energy below 150 Hz (first 300 ms)
        double brightness = 0.0;     // spectral centroid, Hz
        double pitchHz = 0.0;        // Fundamental, 0 = none (noise, chord)
        double vibratoCents = 0.0;   // Deviation around the pitch (regular, 3.5–9 Hz), 0 = none
        double vibratoHz = 0.0;
        double peakDb = -100.0;
        double bpm = 0.0;            // only loops with a clear pulse

        static constexpr int count = 11;
        std::array<float, count> pack() const;
        static Features unpack (const float* v);
    };

    Features measure (const std::vector<float>& mono48k, double fileDuration);

    // Note name for a frequency ("A4"), "" without pitch
    juce::String noteName (double hz);
}
