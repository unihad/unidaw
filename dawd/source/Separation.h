#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <functional>
#include <vector>

// Stem separation as ONNX models via ONNX Runtime, stereo at 44.1 kHz.
// Four stems: SCNet XL IHF by ZFTurbo (graph from tools/build_scnet_graph.py,
// weights in the author's checkpoint) in 11 s segments with 25 % overlap and
// linear ramps.
// Plus MVSep Mega 53 (BS-RoFormer, 53 instrument classes; graph from
// tools/build_mega53_graph.py, weights in the author's checkpoint): 10 s segments, half overlap, crossfades
// over one tenth (like MSST demix). The classes overlap (drums contains
// kick/snare/hh/toms, vocal lead/back vocal; guitar, electric-guitar and
// strings are close to each other).
// tools/fetch_ml.sh downloads models and library.
namespace dawd::separation
{
    constexpr double sampleRate = 44100.0;
    constexpr std::array<const char*, 4> stemNames { "drums", "bass", "other", "vocals" };
    // Output order of mega53 (training.instruments of the config)
    constexpr std::array<const char*, 53> classNames53 {
        "accordion", "acoustic-guitar", "back-vocal", "banjo", "bass", "bassoon", "bells", "bowed_strings", "brass",
        "cello", "clarinet", "congas", "digital-piano", "dobro", "double-bass", "drums", "electric-guitar", "flute",
        "french-horn", "glockenspiel", "guitar", "harmonica", "harp", "harpsichord", "hh", "keys", "kick",
        "lead-vocal", "mandolin", "marimba", "oboe", "organ", "percussion", "piano", "saxophone", "sitar", "snare",
        "strings", "synth", "tambourine", "timpani", "toms", "triangle", "trombone", "trumpet", "tuba", "ukulele",
        "viola", "violin", "vocal", "wind", "wind-chimes", "woodwind" };

    using Stems = std::vector<std::array<std::vector<float>, 2>>;

    // "" if the model for stems (4 or 53) is usable, else the reason
    juce::String available (int stems = 4);

    // left/right: stereo at 44.1 kHz. out: per stem {left, right} in the
    // order of stemNames or classNames53, same length as the input. keep (optional, per stem): assemble only these —
    // the others stay empty (53 classes of a long song otherwise do not fit
    // in memory). progress (0..1) returns false = abort,
    // also while the model loads and in the middle of a segment: it is asked
    // ten times a second, never from two threads at once.
    bool separate (const std::vector<float>& left, const std::vector<float>& right, int stems, Stems& out,
                   const std::function<bool (double)>& progress, juce::String& error,
                   const std::vector<bool>& keep = {});

    // Six stems of a song with mega53, order of the result. The classes
    // overlap and the model may put a drum kit into kick/snare/hh/toms and
    // leave drums almost empty: drums is per time and frequency the loudest of
    // the five. keys holds piano, electric piano and organ. other is what is
    // left of the source, so the six add up to it
    // (docs/decisions/2026-12-26-six-stems-with-mega53.md).
    constexpr std::array<const char*, 6> stemNamesSong { "drums", "bass", "vocals", "guitar", "keys", "other" };

    bool separateSong (const std::vector<float>& left, const std::vector<float>& right, Stems& out,
                       const std::function<bool (double)>& progress, juce::String& error);
}
