#pragma once

#include "Dawd.h"

#include <deque>

// Limiter for the sum (built-in "Limiter"): the engine does not bring one,
// the compressor barely catches peaks. True-peak limiter: the signal runs
// 4x oversampled (polyphase FIR up and down), there a minimum over the
// lookahead window (1.5 ms) determines the required gain,
// then release and a moving average of the same length — the
// gain is small enough at every peak and still smooth (no
// overshoots between samples from control jumps). Ceiling in dB
// (internally 0.2 dB headroom for downsampling), gain before it, release. The
// plugin reports the latency (lookahead + filter) to the engine.
namespace dawd
{
    class LimiterPlugin : public te::Plugin
    {
    public:
        explicit LimiterPlugin (te::PluginCreationInfo);
        ~LimiterPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Limiter"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return numInputs; }
        double getLatencySeconds() override;
        BusLayout getBusses() const override                         { return BusLayout::singlePassThrough(); }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override;
        void reset() override;
        void applyToBuffer (const te::PluginRenderContext&) override;
        void restorePluginStateFromValueTree (const juce::ValueTree&) override;

        juce::CachedValue<float> ceilingDb, gainDb, releaseMs;
        te::AutomatableParameter::Ptr ceilingParam, gainParam, releaseParam;

        static constexpr double lookaheadSeconds = 0.0015;
        static constexpr int os = 4, taps = 48;

        // Measurement in the render (analyze/compareReference): gain reduction and
        // input (before gain), only in render passes, not during
        // playback. resetStats before the render, renderStats after it (message
        // thread; the render runs synchronously). from: measure only from this edit
        // time (seconds) — the pre-roll of renderMixRange does not count.
        struct Stats
        {
            double grSumDb = 0.0, inSumSq = 0.0;
            juce::int64 grCount = 0, inCount = 0;
            float grMaxDb = 0.0f, inPeak = 0.0f;
        };

        void resetStats (double from = 0.0)                          { stats = {}; measureFrom = from; }
        Stats renderStats() const                                    { return stats; }

    private:
        Stats stats;
        double measureFrom = 0.0;
        double sampleRate = 44100.0;
        int window = 264;                                      // Lookahead in 4x samples
        std::array<float, taps> fir {};

        struct Channel
        {
            std::array<float, taps / os> upHist {};            // last 12 input values
            std::vector<float> delay;                          // 4x delay (window - 1)
            std::array<float, taps> downHist {};               // last 48 4x values before downsampling
            int downPos = 0;
        };

        std::vector<Channel> channels;
        std::deque<std::pair<long long, float>> minQ;          // (index, need) ascending
        std::vector<float> avgRing;
        double avgSum = 0.0;
        long long index = 0;
        int delayPos = 0, avgPos = 0, upPos = 0;
        float released = 1.0f;

        void prepare (int numChannels);
    };

    void registerLimiterPlugin (te::Engine&);
}
