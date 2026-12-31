#pragma once

// Signal path of the built-in "Crest Clipper" without engine or JUCE
// dependencies (the plugin in CrestClipper.cpp wraps it).
//
//   in -> drive gain -+-> delay --------------------------------------------+-> overshoot guard -> out
//                     +-> 8x up -> clip curve minus its input -> 8x down ---+
//
// Only what the clipper takes away goes through the oversampling filters;
// the signal itself is just delayed. Below the knee nothing is taken away,
// so the output is the input, sample for sample.
//
// The curve is straight up to the knee and bends into the ceiling above it.
// Softness moves the knee down from the ceiling (0 = hard clip) to silence
// (1 = one tanh over the whole range). The low pass on the way down
// overshoots (up to 2 dB with loud treble). Cutting that off would bring back
// the aliasing the oversampling avoids, so the guard turns the gain down
// around such a peak instead: a short ramp there and back, so every sample
// stays at or below the ceiling. Without an overshoot its gain is exactly 1.

#include "ToneDriveDsp.h"      // Oversampler (8x)

namespace dawd::crestclipper
{
    using Oversampler = tonedrive::Oversampler;

    struct Settings
    {
        double driveDb = 0, ceilingDb = 0, softness = 0;     // softness 0..1
    };

    // What the clipper adds to x (0 below the knee, else against the sign of x)
    inline double clipDelta (double x, double ceiling, double softness)
    {
        const double knee = ceiling * (1.0 - softness), a = std::abs (x);

        if (a <= knee)
            return 0.0;

        const double span = ceiling - knee;
        const double y = span < 1e-9 ? ceiling : knee + span * std::tanh ((a - knee) / span);
        return x < 0 ? a - y : y - a;
    }

    class Processor
    {
    public:
        // The output lags the input by this many samples (the plugin reports it)
        static int latencySamples()       { return Oversampler::latency + guard; }

        void prepare (int numChannels)
        {
            channels.assign ((size_t) std::max (0, numChannels), Channel {});
            started = false;
        }

        void reset()
        {
            for (auto& c : channels)
                c = Channel {};

            started = false;
        }

        // The knobs glide from the last block to these settings over the block
        void process (float* const* data, int numChannels, int numSamples, const Settings& s)
        {
            const Knobs to { std::pow (10.0, s.driveDb / 20.0), std::pow (10.0, s.ceilingDb / 20.0), std::clamp (s.softness, 0.0, 1.0) };

            if (! started)
                last = to;

            started = true;
            const int n = std::min (numChannels, (int) channels.size());

            for (int c = 0; c < n; ++c)
                for (int i = 0; i < numSamples; ++i)
                {
                    const double u = (i + 1.0) / numSamples;
                    data[c][i] = (float) channels[(size_t) c].run (os.fir, data[c][i], { last.gain + u * (to.gain - last.gain),
                                                                                         last.ceiling + u * (to.ceiling - last.ceiling),
                                                                                         last.softness + u * (to.softness - last.softness) });
                }

            last = to;
        }

    private:
        static constexpr int N = Oversampler::os, P = Oversampler::phaseTaps, T = Oversampler::taps, D = Oversampler::latency;
        static constexpr int guard = 16, G = guard + 1;        // length of the ramp in samples

        struct Knobs { double gain = 1, ceiling = 1, softness = 0; };

        // Each history is stored twice in a row, so a window starting at the
        // position is contiguous (no wrap in the loops)
        struct Channel
        {
            std::array<double, 2 * P> up {};       // newest first; up[D] is the delayed signal
            std::array<double, 2 * T> down {};
            int upPos = 0, downPos = 0, quiet = T; // quiet: zeros in a row in `down`
            // overshoot guard, rings of G samples: the signal, the gain each
            // sample needs, the smallest gain of the last G samples
            std::array<double, G> held {}, need = ones(), least = ones();
            int pos = 0, calm = 2 * G;             // calm: samples in a row without an overshoot

            static std::array<double, G> ones()    { std::array<double, G> a; a.fill (1.0); return a; }

            double run (const std::array<double, T>& fir, double in, const Knobs& k)
            {
                static_assert (P > D);
                upPos = upPos == 0 ? P - 1 : upPos - 1;
                up[(size_t) upPos] = up[(size_t) (upPos + P)] = in * k.gain;
                const double* x = up.data() + upPos;
                double y = x[D];

                for (int phase = 0; phase < N; ++phase)
                {
                    double v = 0.0;

                    for (int i = 0; i < P; ++i)
                        v += fir[(size_t) (i * N + phase)] * x[i];

                    const double delta = clipDelta (v, k.ceiling, k.softness);
                    quiet = delta == 0.0 ? std::min (quiet + 1, T) : 0;
                    downPos = downPos == 0 ? T - 1 : downPos - 1;
                    down[(size_t) downPos] = down[(size_t) (downPos + T)] = delta;

                    // phase 0 sits on the input sample: up + down is a whole number of samples
                    if (phase == 0 && quiet < T)
                    {
                        const double* z = down.data() + downPos;
                        double sum = 0.0;

                        for (int i = 0; i < T; ++i)
                            sum += fir[(size_t) i] * z[i];

                        y += sum / N;
                    }
                }

                return hold (y, k.ceiling);
            }

            double hold (double y, double ceiling)
            {
                const double level = std::abs (y);
                pos = pos + 1 == G ? 0 : pos + 1;
                const double out = held[(size_t) (pos + 1 == G ? 0 : pos + 1)];     // guard samples ago
                held[(size_t) pos] = y;
                need[(size_t) pos] = level > ceiling ? ceiling / level : 1.0;
                calm = level > ceiling ? 0 : std::min (calm + 1, 2 * G);

                if (calm >= 2 * G)
                {
                    least[(size_t) pos] = 1.0;
                    return out;
                }

                least[(size_t) pos] = *std::min_element (need.begin(), need.end());
                double sum = 0.0;

                for (const double g : least)
                    sum += g;

                return out * sum / G;
            }
        };

        Oversampler os;
        std::vector<Channel> channels;
        Knobs last;
        bool started = false;
    };
}
