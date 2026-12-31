#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <vector>

// Repair of audio from its surroundings (decision 2026-12-26, audio repair on
// the clip), own code on published methods:
// - clicks: an autoregressive model of the sound around them (Godsill and
//   Rayner) — what the model cannot predict and is over within a few
//   milliseconds is a click; its samples are solved for so that the model fits
//   best (least squares).
// - regions (time x frequency): the sound before and after the region is
//   carried on through it (long autoregressive models from both sides,
//   crossfaded), noise of the measured spectrum fills what they lose; only the
//   band of the region is replaced.
// Samples outside stay untouched (a band-limited region rings a little at
// its edges).
namespace dawd::repair
{
    // Samples [start, end)
    struct Click
    {
        int start = 0, end = 0;
        double strength = 0.0;   // height over the unpredictable part around it
    };

    // Clicks of the audio; sensitivity 0..1 (higher finds quieter ones, 0.5
    // is the default of the op)
    std::vector<Click> findClicks (const juce::AudioBuffer<float>&, double sampleRate, double sensitivity);

    void repairClick (juce::AudioBuffer<float>&, int start, int end);

    // fLow <= 0: from the bottom, fHigh <= 0 or >= Nyquist: to the top
    void repairRegion (juce::AudioBuffer<float>&, double sampleRate, int start, int end, double fLow, double fHigh);
}
