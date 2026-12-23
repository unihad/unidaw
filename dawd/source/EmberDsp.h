#pragma once

// Signal path of the built-in "Ember" without engine or JUCE dependencies
// (the plugin in Ember.cpp wraps it; an offline harness can run it on raw
// samples).
//
//   in (+ hiss) -> drive gain -> 4x up -> asymmetric curve
//      -> 4x down -> high pass, low bell, high shelf, low pass
//      -> output gain -> blend with dry -> output
//
// The curve bends earlier on one side than on the other, so even harmonics
// come first: a soft clip with its own knee per side and a square term
// before it. "Asymmetry" switches to the curve of a tube stage close to
// cutoff (a power law above a soft cutoff, the other side limited): a much
// stronger second harmonic and a little less gain. Each curve is scaled to
// unity gain for small signals; drive is a plain gain before it.
//
// Hiss is a quiet, slightly dark noise before the drive gain: it rises and
// falls with the drive like the noise of a real input stage.
//
// The dry path is delayed by the latency of the 4x filters, so blend mixes
// both at the same place; the plugin reports that latency.
//
// Every number of the curves and the filters lives in Tuning; they were
// fitted to measurements in one search over all settings. The hiss level
// and colour were matched directly to a measured noise floor (the checks
// only count noise that is too loud, so a fit would turn it down).

#include "SaturatorDsp.h"

#include <cstdint>

namespace dawd::ember
{
    using saturator::Biquad;
    using saturator::BiquadState;
    using saturator::Oversampler;

    struct Settings
    {
        double driveDb = 0.0;      // -15..15
        double blend = 100.0;      // 0..100 %
        bool asymmetry = false;
        bool hiss = false;
    };

    // Curve without Asymmetry: soft clip around an operating point with its
    // own knee per side and a slow rise past it, plus a square term before
    // it that levels off (even harmonics already at low levels); gain after
    // it (dB)
    struct SoftCurve
    {
        double scale, offset, sharpPos, sharpNeg, leak, even, evenKnee, outDb;
    };

    // Curve with Asymmetry, the one of a tube stage close to cutoff: input
    // scale, bias (operating point above cutoff), softness of the cutoff,
    // power of the curve above it, limit of the other side with its
    // sharpness and the slow rise past it, gain after it (dB)
    struct TubeCurve
    {
        double scale, bias, soft, power, limit, sharp, leak, outDb;
    };

    struct Tuning
    {
        SoftCurve normal { 2.79283, 0.158636, 4.68946, 3.08842, 0.0184149, -0.217654, 0.119122, 3.82102 };
        TubeCurve asym { 2.18119, 0.293646, 14.7665, 1.70538, 1.51891, 1.53176, 0.020844, 1.58583 };
        // filters after the curve: high pass (Hz, Q), low bell (Hz, dB, Q),
        // high shelf (Hz, dB), low pass (Hz, Q)
        double hpHz = 6.02175, hpQ = 0.692102;
        double lowHz = 23.031, lowDb = 0.492027, lowQ = 0.374448;
        double highHz = 13550.2, highDb = 0.966974;
        double lpHz = 20332.6, lpQ = 0.796567;
        // hiss before the drive: level (dBFS RMS), one-pole low pass (Hz)
        double hissDb = -70.6, hissHz = 3500;
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    class Processor
    {
    public:
        void prepare (double sampleRate, int numChannels)
        {
            rate = sampleRate;
            channels.assign ((size_t) std::max (1, numChannels), Channel());

            for (size_t c = 0; c < channels.size(); ++c)
                channels[c].seed = 0x9E3779B97F4A7C15ull * (c + 1);

            configured = false;
        }

        void reset()
        {
            for (size_t c = 0; c < channels.size(); ++c)
            {
                channels[c] = Channel();
                channels[c].seed = 0x9E3779B97F4A7C15ull * (c + 1);
            }
        }

        static int latencySamples()            { return Oversampler::latency; }

        void setSettings (const Settings& s)
        {
            settings = s;

            if (configured)
                return;

            configured = true;
            const auto& t = tuning();
            using K = Biquad::Kind;
            post.clear();
            post.push_back (Biquad::make (K::highPass, rate, t.hpHz, t.hpQ));
            post.push_back (Biquad::make (K::peak, rate, t.lowHz, t.lowQ, t.lowDb));
            post.push_back (Biquad::make (K::highShelf, rate, t.highHz, 0.7, t.highDb));
            post.push_back (Biquad::make (K::lowPass, rate, t.lpHz, t.lpQ));
            hissLp = 1.0 - std::exp (-2.0 * saturator::pi * t.hissHz / rate);
        }

        // In place, one channel after the other: no shared state
        void process (float* const* data, int numChannels, int numSamples)
        {
            const auto& t = tuning();
            const bool asym = settings.asymmetry;
            auto curve = [&t, asym] (double u) { return asym ? shape (t.asym, u) : shape (t.normal, u); };
            const double drive = dbToGain (std::clamp (settings.driveDb, -15.0, 15.0));
            const double rest = curve (0.0), slope = (curve (1e-6) - curve (-1e-6)) / 2e-6;
            const double outGain = dbToGain (asym ? t.asym.outDb : t.normal.outDb) / slope;
            const double wet = std::clamp (settings.blend, 0.0, 100.0) / 100.0, dry = 1.0 - wet;
            // white noise of unit RMS (uniform, sqrt 3), then the one-pole low
            // pass: its power drops by about pi fc / rate; scaled back
            const double hiss = settings.hiss ? dbToGain (t.hissDb) * std::sqrt (3.0 / std::max (1e-6, hissLp / (2.0 - hissLp))) : 0.0;

            for (int c = 0; c < numChannels && c < (int) channels.size(); ++c)
            {
                auto& st = channels[(size_t) c];
                float* x = data[c];

                for (int i = 0; i < numSamples; ++i)
                {
                    const double in = x[i];
                    double v = in;

                    if (hiss > 0.0)
                    {
                        st.seed ^= st.seed << 13; st.seed ^= st.seed >> 7; st.seed ^= st.seed << 17;
                        const double n = (double) (st.seed >> 11) * (2.0 / 9007199254740992.0) - 1.0;
                        st.hiss += hissLp * (n - st.hiss);
                        v += hiss * st.hiss;
                    }

                    v *= drive;
                    st.upHist[(size_t) st.upPos] = v;
                    double outAcc = 0.0;

                    for (int p = 0; p < Oversampler::os; ++p)
                    {
                        double u = 0.0;

                        for (int k = 0; k < Oversampler::phaseTaps; ++k)
                            u += ovs.fir[(size_t) (p + k * Oversampler::os)]
                                 * st.upHist[(size_t) ((st.upPos - k + Oversampler::phaseTaps) % Oversampler::phaseTaps)];

                        st.downHist[(size_t) st.downPos] = curve (u) - rest;
                        st.downPos = (st.downPos + 1) % Oversampler::taps;

                        if (p == 0)
                            for (int k = 0; k < Oversampler::taps; ++k)
                                outAcc += ovs.fir[(size_t) k] * st.downHist[(size_t) ((st.downPos - 1 - k + 2 * Oversampler::taps) % Oversampler::taps)];
                    }

                    st.upPos = (st.upPos + 1) % Oversampler::phaseTaps;
                    double w = outAcc / Oversampler::os * outGain;

                    for (size_t k = 0; k < post.size(); ++k)
                        w = st.post[k].run (post[k], w);

                    // dry delayed by the latency of the 4x filters
                    st.dryLine[(size_t) st.dryPos] = in;
                    st.dryPos = (st.dryPos + 1) % dryLen;
                    const double d = st.dryLine[(size_t) st.dryPos];
                    x[i] = (float) (dry * d + wet * w);
                }
            }
        }

        static double dbToGain (double db)         { return std::pow (10.0, db / 20.0); }

        // Soft clip: s(scale e(u) + offset) with
        // e(u) = u + even u^2 / (1 + (u / evenKnee)^2) and
        // s(v) = v / (1 + |v|^sharp)^(1/sharp) + leak v (sharp per side)
        static double shape (const SoftCurve& cv, double u)
        {
            const double k = u / cv.evenKnee;
            const double v = cv.scale * (u + cv.even * u * u / (1.0 + k * k)) + cv.offset;
            const double p = v >= 0 ? cv.sharpPos : cv.sharpNeg;
            return v / std::pow (1.0 + std::pow (std::abs (v), p), 1.0 / p) + cv.leak * v;
        }

        // Tube curve: g = softplus (scale u + bias)^power (cutoff below the
        // operating point, softness soft), then the other side limited:
        // g / (1 + (g / limit)^sharp)^(1/sharp) + leak asinh g
        static double shape (const TubeCurve& cv, double u)
        {
            const double v = cv.scale * u + cv.bias, kv = cv.soft * v;
            const double sp = (kv > 30.0 ? v : std::log1p (std::exp (kv)) / cv.soft);
            const double g = std::pow (sp, cv.power);
            return g / std::pow (1.0 + std::pow (g / cv.limit, cv.sharp), 1.0 / cv.sharp) + cv.leak * std::asinh (g);
        }

    private:
        static constexpr int dryLen = Oversampler::latency + 1;

        struct Channel
        {
            std::array<BiquadState, 4> post {};
            std::array<double, Oversampler::phaseTaps> upHist {};
            std::array<double, Oversampler::taps> downHist {};
            std::array<double, dryLen> dryLine {};
            int upPos = 0, downPos = 0, dryPos = 0;
            std::uint64_t seed = 1;
            double hiss = 0.0;
        };

        double rate = 44100.0, hissLp = 0.5;
        Settings settings;
        bool configured = false;
        std::vector<Biquad> post;
        Oversampler ovs;
        std::vector<Channel> channels;
    };
}
