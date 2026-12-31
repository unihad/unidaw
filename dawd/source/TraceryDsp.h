#pragma once

// The additive synth "Tracery", without engine or JUCE code: a module of the
// modular synth engine (ModularDsp.h) and its rack. Up to 128 sines per
// voice; every knob works on the list of partials itself - which ones there
// are, how loud, where, and when they come and go. So there is no filter in
// it and nothing to alias: a partial above the audible range is not computed.

#include "ModularDsp.h"

#include <cstring>

namespace dawd::tracery
{
    constexpr int most = 128;               // partials
    constexpr int drawn = 8;                // partials with a knob of their own
    using List = std::array<float, most>;   // one number per partial, the fundamental first

    struct Tuning
    {
        static constexpr double topHz = 20000.0;       // silent from here on, fading over the last tenth
        static constexpr double settleSeconds = 0.001; // the levels follow the knobs
        static constexpr double octaves = 7.0;         // from the first to the last partial
    };

    // Eight partials at once (GCC and Clang). A processor without AVX does
    // the same in two halves, to the same bit
    using Eight = float __attribute__ ((vector_size (32)));
    using EightInt = int32_t __attribute__ ((vector_size (32)));

    // sin (pi x) for -1 <= x < 1, off by less than 1e-6. No branch and no
    // library call; T is float or Eight
    template <typename T>
    __attribute__ ((always_inline)) inline void sine (const T& x, T& out)
    {
        const T y = x * x;
        out = x * (1.0f - y) * (3.1415913f + y * (-2.02608392f + y * (0.523781345f + y * (-0.0744612891f + y * 0.00597457532f))));
    }

    inline float sine (float x)
    {
        float y;
        sine (x, y);
        return y;
    }

    // To -1 ... 1, for x >= -1
    inline float wrap (float x) { return x - 2.0f * (float) (int) (0.5f * x + 0.5f); }

    __attribute__ ((always_inline)) inline void wrap (Eight& x)
    {
        x -= 2.0f * __builtin_convertvector (__builtin_convertvector (0.5f * x + 0.5f, EightInt), Eight);
    }

    enum class Spectrum { saw, square, triangle, flat, organ, octaves, glass, drawn };

    // Level of partial k = 1 ... most (Spectrum::drawn has knobs instead)
    inline double levelOf (Spectrum s, int k)
    {
        const bool odd = k % 2 == 1;

        switch (s)
        {
            case Spectrum::saw:       return 1.0 / k;
            case Spectrum::square:    return odd ? 1.0 / k : 0.0;
            case Spectrum::triangle:  return odd ? 1.0 / (k * k) : 0.0;
            case Spectrum::flat:      return 1.0;
            case Spectrum::octaves:   return (k & (k - 1)) == 0 ? 1.0 / std::sqrt ((double) k) : 0.0;

            case Spectrum::organ:
                for (auto [n, level] : { std::pair (1, 1.0), { 2, 0.8 }, { 3, 0.6 }, { 4, 0.5 }, { 6, 0.35 }, { 8, 0.4 }, { 10, 0.15 }, { 12, 0.2 }, { 16, 0.25 } })
                    if (n == k)
                        return level;

                return 0.0;

            case Spectrum::glass:     // 1, 4, 9, 16 ...
            {
                const int root = (int) std::lround (std::sqrt ((double) k));
                return root * root == k ? 1.0 / root : 0.0;
            }

            case Spectrum::drawn:     break;
        }

        return 0.0;
    }

    struct Tables
    {
        std::array<List, (size_t) Spectrum::drawn> spectra;
        List octave;   // log2 (k)

        Tables()
        {
            for (int i = 0; i < most; ++i)
            {
                octave[(size_t) i] = (float) std::log2 (i + 1.0);

                for (size_t s = 0; s < spectra.size(); ++s)
                    spectra[s][(size_t) i] = (float) levelOf ((Spectrum) s, i + 1);
            }
        }
    };

    inline const Tables& tables()
    {
        static const Tables t;
        return t;
    }

    //==========================================================================
    // What sounds: level, its way per sample, phase (-1 ... 1) and frequency
    // as a multiple of the fundamental
    struct Bank
    {
        alignas (32) List gain {}, slide {}, phase {}, ratio {};
        size_t used = 0;   // partials up to the last one that sounds, a multiple of eight
    };

    // Adds up n samples of the bank and moves it on. moved: turns of the
    // fundamental up to each sample and, behind them, to the end; times two.
    // steady: all steps are the same
#if defined (__x86_64__) && defined (__GNUC__) && ! defined (__clang__)
    __attribute__ ((target_clones ("avx2", "default")))
#endif
    inline void addUp (Bank& b, const float* moved, bool steady, float* out, int n)
    {
        std::array<Eight, modular::maxSteps> sum;
        std::memset (sum.data(), 0, sizeof (Eight) * (size_t) n);

        for (size_t i = 0; i < b.used; i += 8)
        {
            Eight level, rise, phase, ratio;
            std::memcpy (&level, &b.gain[i], sizeof (Eight));
            std::memcpy (&rise, &b.slide[i], sizeof (Eight));
            std::memcpy (&phase, &b.phase[i], sizeof (Eight));
            std::memcpy (&ratio, &b.ratio[i], sizeof (Eight));

            if (steady)
            {
                // The sine as a swing: its way per sample turns back by its
                // height. It starts anew with every block, so no error grows
                const Eight half = 0.5f * moved[1] * ratio;
                Eight middle = phase - half + 0.5f, turn = half, y, way, pull;
                wrap (middle);
                wrap (turn);
                sine (phase, y);
                sine (middle, way);
                sine (turn, pull);
                pull *= 2.0f;
                way *= pull;
                pull *= pull;

                for (size_t k = 0; k < (size_t) n; ++k)
                {
                    sum[k] += level * y;
                    level += rise;
                    way -= pull * y;
                    y += way;
                }
            }
            else
            {
                for (size_t k = 0; k < (size_t) n; ++k)
                {
                    Eight at = phase + ratio * moved[k], y;
                    wrap (at);
                    sine (at, y);
                    sum[k] += level * y;
                    level += rise;
                }
            }

            level = level > 0.0f ? level : level - level;
            phase += ratio * moved[n];
            wrap (phase);
            std::memcpy (&b.gain[i], &level, sizeof (Eight));
            std::memcpy (&b.phase[i], &phase, sizeof (Eight));
        }

        for (size_t k = 0; k < (size_t) n; ++k)
        {
            const Eight& x = sum[k];
            out[k] = (x[0] + x[1] + x[2] + x[3]) + (x[4] + x[5] + x[6] + x[7]);
        }
    }

    // The oscillator bank with its FM input
    class PartialsModule : public modular::Module
    {
    public:
        // The knobs in the order of partialsKind()
        enum Knob { spectrumA, spectrumB, morph, count, tilt, oddEven, comb, combWidth, combShift, partial1,
                    stretch = partial1 + drawn, scatter, bloom, damp, shimmer, shimmerRate, pitch, level, fm, numKnobs };

        void prepare (double, uint32_t seed) override
        {
            rung::Random random { seed };
            spread = random.next();
            shapeKnobs.fill (-1.0e9);
            placeKnobs.fill (-1.0e9);
            dampStep = -1.0;
            slopeNow = -1000.0f;

            for (size_t i = 0; i < most; ++i)
            {
                place[i] = i == 0 ? 0.0f : (float) random.next();   // the fundamental keeps the pitch
                pace[i] = (float) (1.0 + 0.5 * random.next());
                glimmer[i] = (float) random.next();
                begin[i] = (float) random.next();
            }

            reset();
        }

        void reset() override
        {
            bank.phase = begin;
            bank.gain.fill (0.0f);
            bank.slide.fill (0.0f);
            start (0.0);
            fresh = true;
        }

        void start (double) override
        {
            age = 0.0;
            fall.fill (1.0f);
        }

        void control (const double* p, const modular::Context& c) override
        {
            const auto& octave = tables().octave;
            const double seconds = c.steps / c.rate;
            updateShape (p);
            updatePlaces (p);
            List goal = shape;

            if (p[damp] > 0.0)
            {
                if (const double fallen = p[damp] * seconds / decibelsPerOctave; fallen != dampStep)
                {
                    dampStep = fallen;

                    for (size_t i = 0; i < most; ++i)
                        dampFactor[i] = std::exp2 (-(float) fallen * octave[i]);
                }

                for (size_t i = 0; i < most; ++i)
                {
                    goal[i] *= fall[i];
                    fall[i] = fall[i] * dampFactor[i] + 1.0e-20f;   // never a denormal
                }
            }

            if (const double whole = p[bloom] / 1000.0; age < whole)
            {
                // the fundamental at once, then one octave of partials after the other
                const float at = (float) (Tuning::octaves * age / whole) + 1.0f;

                for (size_t i = 0; i < most; ++i)
                    goal[i] *= std::min (1.0f, std::max (0.0f, at - octave[i]));
            }

            if (p[shimmer] > 0.0)
            {
                // every partial has a slow wave of its own; phases -1 ... 1
                const float depth = 0.5f * (float) p[shimmer] / 100.0f, turn = 2.0f * (float) (p[shimmerRate] * seconds);

                for (size_t i = 0; i < most; ++i)
                {
                    goal[i] *= 1.0f - depth + depth * sine (glimmer[i]);
                    const float x = glimmer[i] + turn * pace[i];
                    glimmer[i] = x >= 1.0f ? x - 2.0f : x;
                }
            }

            age += seconds;
            step = rung::midiHz (c.note + p[pitch] + 0.25 * c.wander * c.wander * spread) / c.rate;

            const float top = (float) (std::min (Tuning::topHz, 0.225 * c.rate) / (c.rate * step));   // as a ratio
            const float loud = (float) (modular::full * p[level] / 100.0);
            const float settle = fresh ? 1.0f : (float) (1.0 - std::exp (-seconds / Tuning::settleSeconds));

            for (size_t i = 0; i < most; ++i)
            {
                const float heard = std::min (1.0f, std::max (0.0f, 10.0f * (1.0f - bank.ratio[i] / top)));
                bank.gain[i] = bank.gain[i] < 1.0e-8f ? 0.0f : bank.gain[i];   // what rounding left
                const float to = bank.gain[i] + settle * (loud * goal[i] * heard - bank.gain[i]);
                const float end = to < 1.0e-7f ? 0.0f : to;
                bank.slide[i] = fresh ? 0.0f : (end - bank.gain[i]) / (float) c.steps;
                bank.gain[i] = fresh ? end : bank.gain[i];
            }

            auto& used = bank.used;
            used = most;

            while (used > 0 && bank.gain[used - 1] <= 0.0f && bank.slide[used - 1] <= 0.0f)
                --used;

            used = (used + 7) / 8 * 8;

            const double goalFm = p[fm] / (100.0 * modular::full);
            depthFm = fresh ? goalFm : depthFm;
            slideFm = (goalFm - depthFm) / c.steps;
            fresh = false;
        }

        void process (const double* const* in, double* out, int n) override
        {
            std::array<float, modular::maxSteps + 1> moved;
            std::array<float, modular::maxSteps> sum;
            double at = 0.0;

            for (int k = 0; k < n; ++k)
            {
                moved[(size_t) k] = (float) (2.0 * at);
                // as in OscModule: the frequency never turns round
                at += in[0] == nullptr ? step : step * std::max (0.0, 1.0 + (depthFm + slideFm * k) * in[0][k]);
            }

            moved[(size_t) n] = (float) (2.0 * at);
            addUp (bank, moved.data(), in[0] == nullptr && n > 1, sum.data(), n);
            depthFm += slideFm * n;
            std::copy (sum.begin(), sum.begin() + n, out);
        }

    private:
        static constexpr double decibelsPerOctave = 6.0205999;   // of a level that halves with the octave

        template <size_t size>
        static bool same (std::array<double, size>& last, const double* p)
        {
            if (std::equal (last.begin(), last.end(), p))
                return true;

            std::copy (p, p + size, last.begin());
            return false;
        }

        // Levels of the partials as the knobs draw them, always equally loud
        void updateShape (const double* p)
        {
            if (same (shapeKnobs, p))
                return;

            const auto& t = tables();
            const auto spectrum = [&] (int knob) -> List
            {
                const auto s = (Spectrum) std::clamp ((int) p[knob], 0, (int) Spectrum::drawn);

                if (s != Spectrum::drawn)
                    return t.spectra[(size_t) s];

                List own {};

                for (size_t i = 0; i < drawn; ++i)
                    own[i] = (float) (p[partial1 + i] / 100.0);

                return own;
            };

            const List a = spectrum (spectrumA), b = spectrum (spectrumB);
            const float mix = (float) (p[morph] / 100.0), slope = (float) (p[tilt] / decibelsPerOctave), last = (float) p[count];
            const float even = (float) std::min (1.0, 1.0 + p[oddEven] / 100.0), odd = (float) std::min (1.0, 1.0 - p[oddEven] / 100.0);
            const float hollow = (float) (0.5 * p[comb] / 100.0), perPartial = (float) (1.0 / p[combWidth]), shift = (float) (p[combShift] / 100.0);
            float power = 0.0f;

            if (slope != slopeNow)
            {
                slopeNow = slope;

                for (size_t i = 0; i < most; ++i)
                    tilted[i] = std::exp2 (slope * t.octave[i]);
            }

            for (size_t i = 0; i < most; ++i)
            {
                float x = a[i] + mix * (b[i] - a[i]);
                x *= std::min (1.0f, std::max (0.0f, last - (float) i));   // the last one fades in

                if (i > 0)
                    x *= i % 2 == 1 ? even : odd;

                x *= tilted[i];

                if (hollow > 0.0f)
                {
                    const float turn = (float) i * perPartial - shift + 1.25f;   // a cosine, 1 at the fundamental
                    x *= 1.0f - hollow + hollow * sine (wrap (2.0f * turn));
                }

                shape[i] = x;
                power += x * x;
            }

            // as loud as a saw of full height
            const float scale = power > 1.0e-12f ? std::sqrt (2.0f / 3.0f / power) : 0.0f;

            for (auto& x : shape)
                x *= scale;
        }

        // Frequencies as multiples of the fundamental
        void updatePlaces (const double* p)
        {
            if (same (placeKnobs, p + stretch))
                return;

            const double wide = 1.0 + p[stretch] / 1200.0, off = p[scatter] / 1200.0;

            for (size_t i = 0; i < most; ++i)
                bank.ratio[i] = std::exp2 ((float) (wide * tables().octave[i] + off * place[i]));
        }

        std::array<double, partial1 + drawn> shapeKnobs {};
        std::array<double, 2> placeKnobs {};
        Bank bank;
        List shape {}, tilted {}, fall {}, dampFactor {};
        List begin {}, place {}, pace {}, glimmer {};   // random, one per partial
        double spread = 0.0, dampStep = -1.0, age = 0.0, step = 0.0, depthFm = 0.0, slideFm = 0.0;
        float slopeNow = -1000.0f;
        bool fresh = true;
    };

    inline modular::Kind partialsKind()
    {
        using namespace modular;
        const std::vector<std::string> names { "Saw", "Square", "Triangle", "Flat", "Organ", "Octaves", "Glass", "Drawn" };
        std::vector<ParamSpec> p { choice ("SpectrumA", "Spectrum A", names), choice ("SpectrumB", "Spectrum B", names, (int) Spectrum::organ), percent ("Morph", "Morph", 0.0),
                                   { "Count", "Count", "", 1.0, (double) most, 64.0, 16.0 }, { "Tilt", "Tilt", "dB/oct", -24.0, 12.0, 0.0 },
                                   { "OddEven", "Odd Even", "%", -100.0, 100.0, 0.0 },
                                   percent ("Comb", "Comb", 0.0), { "CombWidth", "Comb Width", "", 2.0, 64.0, 8.0, 12.0 }, percent ("CombShift", "Comb Shift", 0.0) };
        const double first[drawn] = { 100.0, 60.0, 40.0, 30.0, 20.0, 15.0, 10.0, 5.0 };

        for (int i = 0; i < drawn; ++i)
            p.push_back (percent ("Partial" + std::to_string (i + 1), "Partial " + std::to_string (i + 1), first[i]));

        for (auto& more : std::vector<ParamSpec> { { "Stretch", "Stretch", "ct", -600.0, 600.0, 0.0 }, { "Scatter", "Scatter", "ct", 0.0, 100.0, 0.0, 15.0 },
                                                   { "Bloom", "Bloom", "ms", 0.0, 10000.0, 0.0, 1000.0 }, { "Damp", "Damp", "dB/s", 0.0, 400.0, 0.0, 40.0 },
                                                   percent ("Shimmer", "Shimmer", 0.0), { "ShimmerRate", "Shimmer Rate", "Hz", 0.02, 20.0, 1.0, 2.0, 2 },
                                                   { "Pitch", "Pitch", "st", -36.0, 36.0, 0.0, 0.0, 2 }, percent ("Level", "Level", 100.0), percent ("Fm", "FM", 0.0) })
            p.push_back (more);

        return { "Partials", p, { "FM" }, true, false, make<PartialsModule>() };
    }

    // The partials straight to the output, noise through a filter beside them
    // as breath, two LFOs and two envelopes
    inline modular::Rack traceryRack()
    {
        using namespace modular;
        Rack r;
        r.slots.push_back ({ partialsKind(), "partials", "Partials", "", "" });
        r.slots.push_back ({ noiseKind(), "noise", "Noise", "Noise ", "" });
        r.slots.push_back ({ multiKind(), "multi", "Filter", "Filter ", "" });

        for (std::string n : { "1", "2" })
            r.slots.push_back ({ lfoKind(), "lfo" + n, "LFO " + n, "LFO ", " " + n });

        for (std::string n : { "1", "2" })
            r.slots.push_back ({ envelopeKind(), "env" + n, "Env " + n, "Env ", " " + n });

        r.slots.push_back ({ ampKind(), "amp", "Amp", "Amp ", "" });
        r.cables = { { "Partials", "Amp" }, { "Noise", "Filter" }, { "Filter", "Amp" } };
        return std::move (r).finish();
    }
}
