#pragma once

#include "AnalysisSource.h"
#include "../VoiceAnalysis.h"

// Measurement for matchSound/tuneSound (ops/SoundMatch.cpp) — the same analysis
// as describeVoice/describeTimbre (ops/Voice.cpp). The reference is measured
// once; each candidate plays its notes and is measured with its notes
// (envelope and sound at the same spots), glide from the candidate's own
// note detection.
namespace dawd
{
    struct MeasuredSound
    {
        AnalysisSource src;              // stereo: what was measured (high-pass filtered at minPitch)
        voice::Voice v;                  // reference: notes and grid; candidate: own note detection (glide)
        voice::Timbre tb;
        std::vector<float> clap;         // CLAP vector (mono 48 kHz, at most 10 s), empty without model
        juce::StringArray classes;       // "synth pad 0.31", best first
        double bpm = 0.0;
        juce::String gridFrom;
    };

    // Reference: file (+ start/end) or the mix (section, start/end, track)
    // like describeTimbre, without timeline. Error text or "".
    juce::String measureSoundReference (DawdContext&, const juce::var& spec, MeasuredSound&);

    // Candidate: a file that plays the reference's notes from second 0.
    // hitSec > 0: the CLAP vector of the hits only (hitVector)
    juce::String measureSoundCandidate (DawdContext&, const MeasuredSound& ref, const juce::File& file, MeasuredSound&, double hitSec = 0.0);

    // CLAP vector of the first hitSec of every onset, one after the other:
    // without pauses and tails, so another rhythm or note length does not
    // count as another sound. Empty without model; classes: like MeasuredSound
    std::vector<float> hitVector (const std::vector<std::vector<float>>& stereo, const std::vector<voice::Note>& notes, double hitSec,
                                  juce::StringArray& classes);
}
