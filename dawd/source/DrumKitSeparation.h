#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <functional>
#include <vector>

// Drum stem into kick, snare, hi-hat, toms and cymbals with the Inverse Drum
// Machine (Torres, Peeters, Richard 2025; code and weights Apache-2.0) as two
// ONNX models: one reads hits, velocities and a kit profile from the mel
// spectrogram, one synthesizes a one-shot per drum for that profile. The
// one-shots placed on the hits are only the mask (Wiener) — what comes out is
// always the source, split up, never synthetic sound. The five parts add up
// to the source; what no hit explains (long tails, noise) goes to the cymbals.
//
// Own additions (decision docs/decisions/2026-12-25-drum-stems-inverse-drum-machine.md):
// level brought to full scale first, hits the model is unsure about are taken
// where the audio has an onset, hits of unidaw's own detector (DrumAnalysis)
// are added, and the gains of the hits are fitted to the
// audio, which takes wrong ones back out.
namespace dawd::drumkit
{
    constexpr double sampleRate = 44100.0;
    constexpr double maxSeconds = 600.0;
    constexpr std::array<const char*, 5> partNames { "kick", "snare", "hihat", "toms", "cymbals" };

    using Parts = std::vector<std::array<std::vector<float>, 2>>;

    // "" if the models are usable, else the reason
    juce::String available();

    // left/right: stereo at 44.1 kHz; out: per part {left, right} in the order
    // of partNames. progress (0..1) returns false = abort.
    bool separate (const std::vector<float>& left, const std::vector<float>& right, Parts& out,
                   const std::function<bool (double)>& progress, juce::String& error);
}
