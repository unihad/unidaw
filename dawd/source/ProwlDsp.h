#pragma once

// Signal path of the built-in "Prowl" (moving resonant filter) without
// engine or JUCE dependencies (the plugin in Prowl.cpp wraps it; an offline
// harness can run it on raw samples).
//
//   in -> Input -> stage 1 -> 2x up -> filter -> 2x down
//      -> Output and level motion -> stage 2 -> limit at full scale
//      -> blend with the dry input -> out
//   in -> peak per control block -> motion -> cutoff, resonance, level
//
// Filter and stages are in FilterCore.h, the motion in FilterMotion.h. One
// motion moves both sides; Spread puts their cutoffs apart.

#include "FilterCore.h"
#include "FilterMotion.h"

#include <utility>
#include <vector>

namespace dawd::prowl
{
    // Settings of the knobs
    struct Settings
    {
        filter::Shape shape = filter::Shape::lowPass;
        int poles = 4;
        double cutoffHz = 1000.0, resonanceDb = 6.0;
        double depth = 0.0;                                      // 0..1, scales the three below
        double cutoffMotion = 0.0;                               // octaves at motion 1
        double resonanceMotion = 0.0, levelMotion = 0.0;         // dB at motion 1
        double spread = 0.0;                                     // octaves from left to right
        double inputDb = 0.0, outputDb = 0.0;
        filter::Color color = filter::Color::warm;
        double blend = 1.0;                                      // 0 dry .. 1 wet
        motion::Settings motion;
    };

    // Position of the song for the block that process() gets
    struct Position
    {
        double pulses = 0.0;           // at the first sample
        double pulsesPerSecond = 2.0;
        double origin = -1.0;          // samples since the start of the free wave's clock at the first sample; below 0: blocks count from reset()
    };

    class Processor
    {
    public:
        static constexpr int latencySamples = filter::Oversampler::latencySamples;
        static constexpr double lowestHz = 5.0, highestHz = 20000.0;

        void prepare (double sampleRate, int numChannels)
        {
            rate = sampleRate;
            control = std::max (1, (int) std::lround (32.0 * rate / 44100.0));
            gridOffset = (int) std::lround (4.0 * rate / 44100.0);
            channels.assign ((size_t) std::max (0, numChannels), {});
            reset();
        }

        void reset()
        {
            for (auto& c : channels)
            {
                c = {};
                c.first.prepare (rate, false);
                c.second.prepare (rate, true);
                c.filter.prepare (2.0 * rate);
            }

            source.reset();
            peak = 0.0;
            fill = 0;
            fresh = true;
        }

        void setSettings (const Settings& s) { settings = s; }

        void process (float* const* data, int numChannels, int numSamples, const Position& pos)
        {
            const auto& s = settings;
            const int chans = std::min (numChannels, (int) channels.size());
            const double perSample = pos.pulsesPerSecond / rate, in = filter::dbToGain (s.inputDb);
            const double mix = std::clamp (s.blend, 0.0, 1.0) * filter::pi / 2.0, wet = std::sin (mix), dry = std::cos (mix);
            bool partial = false;

            // The control blocks start a fixed number of samples after the
            // start of the free wave's clock (measured): where a jump of the
            // wave falls in its block decides how the filter rings after it.
            // After reset() or a seek the first block is a shorter one.
            if (pos.origin >= 0.0)
            {
                const auto wanted = (int) (((std::llround (pos.origin) - gridOffset) % control + control) % control);
                partial = wanted != fill;
                fill = wanted;
            }

            for (int i = 0; i < numSamples; ++i)
            {
                if (fill == 0 || std::exchange (partial, false))
                {
                    const int left = control - fill;
                    moveTo (chans, source.advance (s.motion, peak, left / rate, pos.pulses + (i + left) * perSample, pos.pulsesPerSecond), left);
                    peak = 0.0;
                }

                gain += (nextGain - gain) / (control - fill);

                for (int c = 0; c < chans; ++c)
                {
                    auto& st = channels[(size_t) c];
                    const double x = data[c][i];
                    peak = std::max (peak, std::abs (x));
                    double y = st.first.process (s.color, x * in);
                    y = st.oversampler.process (y, [&st] (double v) { return st.filter.process (v); }, true);
                    y = filter::clip (st.second.process (s.color, y * gain));
                    data[c][i] = (float) (wet * y + dry * st.dryDelay.process (x, [] (double v) { return v; }, true));
                }

                if (++fill == control)
                    fill = 0;
            }
        }

    private:
        struct Channel
        {
            filter::Stage first, second;
            filter::Oversampler oversampler;
            filter::Filter filter;
            filter::Oversampler dryDelay;   // dry gets the 23.25 samples of the wet path, like the original
        };

        // Where everything slides to within the next control block
        void moveTo (int chans, double motion, int samples)
        {
            const auto& s = settings;
            const double amount = motion * s.depth;
            nextGain = filter::dbToGain (s.outputDb + s.levelMotion * amount);

            if (std::exchange (fresh, false))
                gain = nextGain;

            for (int c = 0; c < chans; ++c)
            {
                const double side = c == 0 ? -0.5 : (c == 1 ? 0.5 : 0.0);
                const double hz = s.cutoffHz * std::exp2 (s.cutoffMotion * amount + (chans > 1 ? side * s.spread : 0.0));
                channels[(size_t) c].filter.set (s.shape, s.poles, std::clamp (hz, lowestHz, highestHz), s.resonanceDb + s.resonanceMotion * amount, 2 * samples);
            }
        }

        double rate = 44100.0, gain = 1.0, nextGain = 1.0, peak = 0.0;
        int control = 32, gridOffset = 4, fill = 0;
        Settings settings;
        motion::Motion source;
        bool fresh = true;
        std::vector<Channel> channels;
    };
}
