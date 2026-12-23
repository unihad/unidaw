#pragma once

// Signal path of the built-in "Twin Prowl" (two moving resonant filters)
// without engine or JUCE dependencies (the plugin in TwinProwl.cpp wraps
// it; an offline harness can run it on raw samples).
//
//   in -> Input -> 2x up -> filters and color -> 2x down -> Output
//      -> limit at full scale -> blend with the dry input -> out
//   in -> peak per control block -> motion -> cutoff, resonance and level
//      of each filter
//
//   series:    filter 1 -> level 1 -> color -> filter 2 -> level 2
//   parallel:  (filter 1 -> level 1) + (filter 2 -> level 2) -> color
//
// In series filter 2 also shapes the harmonics of the color.
// The filters and the limit are in FilterCore.h, the motion in
// FilterMotion.h. One motion moves both filters on both sides; each filter
// has its own amounts, so the two can move against each other.

#include "FilterCore.h"
#include "FilterMotion.h"

#include <utility>
#include <vector>

namespace dawd::twinprowl
{
    struct FilterSettings
    {
        filter::Shape shape = filter::Shape::lowPass;
        int poles = 2;
        double cutoffHz = 1000.0, resonanceDb = 0.0, levelDb = 0.0;
        double cutoffMotion = 0.0;                               // octaves at motion 1
        double resonanceMotion = 0.0, levelMotion = 0.0;         // dB at motion 1
    };

    // Settings of the knobs
    struct Settings
    {
        std::array<FilterSettings, 2> filters {};
        bool parallel = false;
        double shift = 0.0;                                      // octaves, both cutoffs
        double depth = 0.0;                                      // 0..1, scales the motion of all
        double inputDb = 0.0, outputDb = 0.0;
        filter::Color color = filter::Color::clean;
        double blend = 1.0;                                      // 0 dry .. 1 wet
        motion::Settings motion;
    };

    // Position of the song for the block that process() gets
    struct Position
    {
        double pulses = 0.0;           // at the first sample
        double pulsesPerSecond = 2.0;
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
            channels.assign ((size_t) std::max (0, numChannels), {});
            reset();
        }

        void reset()
        {
            for (auto& c : channels)
            {
                c = {};
                c.stage.prepare (2.0 * rate, false);

                for (auto& f : c.filters)
                    f.prepare (2.0 * rate);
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
            const double perSample = pos.pulsesPerSecond / rate, in = filter::dbToGain (s.inputDb), out = filter::dbToGain (s.outputDb);
            const double mix = std::clamp (s.blend, 0.0, 1.0) * filter::pi / 2.0, wet = std::sin (mix), dry = std::cos (mix);

            for (int i = 0; i < numSamples; ++i)
            {
                if (fill == 0)
                {
                    moveTo (chans, source.advance (s.motion, peak, control / rate, pos.pulses + (i + control) * perSample, pos.pulsesPerSecond));
                    peak = 0.0;
                }

                for (size_t f = 0; f < 2; ++f)
                    gains[f] += (nextGains[f] - gains[f]) / (control - fill);

                for (int c = 0; c < chans; ++c)
                {
                    auto& st = channels[(size_t) c];
                    const double x = data[c][i];
                    peak = std::max (peak, std::abs (x));
                    double y = st.oversampler.process (x * in, [&] (double v) {
                        const double first = gains[0] * st.filters[0].process (v);

                        if (s.parallel)
                            return st.stage.process (s.color, first + gains[1] * st.filters[1].process (v));

                        return gains[1] * st.filters[1].process (st.stage.process (s.color, first));
                    }, true);
                    y = filter::clip (y * out);
                    data[c][i] = (float) (wet * y + dry * st.dryDelay.process (x, [] (double v) { return v; }, true));
                }

                if (++fill == control)
                    fill = 0;
            }
        }

    private:
        struct Channel
        {
            filter::Oversampler oversampler;
            std::array<filter::Filter, 2> filters;
            filter::Stage stage;
            filter::Oversampler dryDelay;   // dry gets the 23.25 samples of the wet path, like the original
        };

        // New targets for the next control block
        void moveTo (int chans, double motion)
        {
            const double amount = motion * settings.depth;

            for (size_t i = 0; i < 2; ++i)
            {
                const auto& f = settings.filters[i];
                const double hz = std::clamp (f.cutoffHz * std::exp2 (settings.shift + f.cutoffMotion * amount), lowestHz, highestHz);
                nextGains[i] = filter::dbToGain (f.levelDb + f.levelMotion * amount);

                for (int c = 0; c < chans; ++c)
                    channels[(size_t) c].filters[i].set (f.shape, f.poles, hz, f.resonanceDb + f.resonanceMotion * amount, 2 * control);
            }

            if (std::exchange (fresh, false))
                gains = nextGains;
        }

        double rate = 44100.0;
        std::array<double, 2> gains { 1.0, 1.0 }, nextGains { 1.0, 1.0 };
        int control = 32, fill = 0;
        Settings settings;
        motion::Motion source;
        double peak = 0.0;
        bool fresh = true;
        std::vector<Channel> channels;
    };
}
