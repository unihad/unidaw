#pragma once

#include <juce_core/juce_core.h>

#include <memory>
#include <vector>

// Sound vectors with CLAP (LAION larger_clap_general, Apache 2.0) via ONNX
// Runtime: audio and text land in the same 512-dim. space — a query
// "metallic snare" and a sample are thus directly comparable (cosine), a
// sample with another one just the same. Audio encoder int8-quantized (same
// matches as fp32, faster), text encoder fp32 (int8 shifts the
// matches). tools/fetch_ml.sh downloads models and tokenizer to dawd/models/.
namespace dawd::clap
{
    constexpr int dim = 512;
    constexpr double sampleRate = 48000.0;
    constexpr int windowSamples = 480000;   // 10 s per window

    // "" if usable, else the reason (ONNX Runtime or model missing)
    juce::String available();

    // Log-mel like ClapFeatureExtractor (rand_trunc/repeatpad): shorter
    // windows are repeated and padded with silence, then 1001 frames
    // x 64 mel bands (Slaney), dB. audio: mono at 48 kHz, at most 10 s.
    std::vector<float> logMel (const float* audio, size_t length);

    // One encoder per thread (own ONNX session with one thread — several
    // sessions in parallel use the cores better than one with many threads)
    class AudioEncoder
    {
    public:
        AudioEncoder();
        ~AudioEncoder();

        // Normalized vector per 10 s window; empty on error (error set)
        std::vector<float> embed (const float* audio, size_t length, juce::String& error);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl;
    };

    // Normalized text vector (English). Loads model and tokenizer on the
    // first call; thread-safe.
    std::vector<float> embedText (const juce::String& text, juce::String& error);

    // RoBERTa byte-level BPE like tokenizer.json (with <s> ... </s>); for tests
    std::vector<int> tokenize (const juce::String& text, juce::String& error);

    // Vector as text for JSON catalogs (preset/sound catalogs in
    // plugin-profiles/): int8 (x127) as base64, 512 bytes -> ~700 characters.
    // decode normalizes again; empty on wrong length.
    juce::String encode (const std::vector<float>& v);
    std::vector<float> decode (const juce::String& text);
    // Cosine of normalized vectors
    float similarity (const std::vector<float>& a, const std::vector<float>& b);
}
