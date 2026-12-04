#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <functional>
#include <vector>

// Stem separation with HT-Demucs v4 (Meta) as an ONNX model (exports from
// StemSplit) via ONNX Runtime: stereo at 44.1 kHz in 7.8 s segments with
// 25 % overlap and linear ramps (like its infer.py). Two models:
// htdemucs (four stems) and htdemucs_6s (plus guitar and piano — splits
// the other range further, e.g. pad and struck chords).
// Plus MVSep Mega 53 (BS-RoFormer, 53 instrument classes; own export
// with tools/export_mega53.py): 10 s segments, half overlap, crossfades
// over one tenth (like MSST demix). The classes overlap (drums contains
// kick/snare/hh/toms, vocal lead/back vocal; guitar, electric-guitar and
// strings are close to each other).
// tools/fetch_ml.sh downloads models and library.
namespace dawd::separation
{
    constexpr double sampleRate = 44100.0;
    constexpr std::array<const char*, 4> stemNames { "drums", "bass", "other", "vocals" };
    // Output order of htdemucs_6s
    constexpr std::array<const char*, 6> stemNames6 { "drums", "bass", "other", "vocals", "guitar", "piano" };
    // Output order of mega53 (training.instruments of the config)
    constexpr std::array<const char*, 53> classNames53 {
        "accordion", "acoustic-guitar", "back-vocal", "banjo", "bass", "bassoon", "bells", "bowed_strings", "brass",
        "cello", "clarinet", "congas", "digital-piano", "dobro", "double-bass", "drums", "electric-guitar", "flute",
        "french-horn", "glockenspiel", "guitar", "harmonica", "harp", "harpsichord", "hh", "keys", "kick",
        "lead-vocal", "mandolin", "marimba", "oboe", "organ", "percussion", "piano", "saxophone", "sitar", "snare",
        "strings", "synth", "tambourine", "timpani", "toms", "triangle", "trombone", "trumpet", "tuba", "ukulele",
        "viola", "violin", "vocal", "wind", "wind-chimes", "woodwind" };

    using Stems = std::vector<std::array<std::vector<float>, 2>>;

    // "" if the model for stems (4, 6 or 53) is usable, else the reason
    juce::String available (int stems = 4);

    // left/right: stereo at 44.1 kHz. out: per stem {left, right} in the
    // order of stemNames, stemNames6 or classNames53, same length
    // as the input. keep (optional, per stem): assemble only these —
    // the others stay empty (53 classes of a long song otherwise do not fit
    // in memory). progress (0..1) returns false = abort.
    bool separate (const std::vector<float>& left, const std::vector<float>& right, int stems, Stems& out,
                   const std::function<bool (double)>& progress, juce::String& error,
                   const std::vector<bool>& keep = {});
}
