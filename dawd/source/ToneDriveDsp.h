#pragma once

// Signal path of the built-in "Tone Drive" without engine or JUCE
// dependencies (the plugin in ToneDrive.cpp wraps it; an offline harness
// can run it on raw samples).
//
//   in -> low cut (one pole) -> bass shelf -> bass bump -> middle peak -> treble shelf
//      -> push gain -> 8x up -> asymmetric soft clip -> 8x down
//      -> output gain (part of the push comes back off) -> air peak
//      -> top low pass -> out
//
// All three tone bands sit before the clipper, so a boost also drives it
// harder. The clipper is static (no level follower): a polynomial bend
// for the low-level harmonics, then a soft limit per side — the positive
// side limits near full scale, the negative side earlier.
//
// The shelves and the peak do not keep one shape over their range: corner,
// Q and gain of each band are tables over the knob (points in dB, linear
// between them, log for frequency and Q), fitted together with the clipper
// and the fixed filters in one search over all settings.

#include <array>
#include <cmath>
#include <algorithm>
#include <vector>

namespace dawd::tonedrive
{
    constexpr double pi = 3.14159265358979323846;

    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;

        enum class Kind { lowPass, peak, lowShelf, highShelf };

        static Biquad make (Kind kind, double rate, double f, double q, double gainDb = 0.0)
        {
            f = std::clamp (f, 1.0, rate * 0.49);
            q = std::max (q, 0.05);
            const double A = std::pow (10.0, gainDb / 40.0), w = 2 * pi * f / rate;
            const double cw = std::cos (w), sw = std::sin (w), al = sw / (2 * q);
            double b[3] {}, a[3] {};

            switch (kind)
            {
                case Kind::lowPass: b[0] = (1 - cw) / 2; b[1] = 1 - cw; b[2] = (1 - cw) / 2; a[0] = 1 + al; a[1] = -2 * cw; a[2] = 1 - al; break;
                case Kind::peak:    b[0] = 1 + al * A; b[1] = -2 * cw; b[2] = 1 - al * A; a[0] = 1 + al / A; a[1] = -2 * cw; a[2] = 1 - al / A; break;
                case Kind::lowShelf:
                {
                    const double sa = 2 * std::sqrt (A) * al;
                    b[0] = A * ((A + 1) - (A - 1) * cw + sa); b[1] = 2 * A * ((A - 1) - (A + 1) * cw); b[2] = A * ((A + 1) - (A - 1) * cw - sa);
                    a[0] = (A + 1) + (A - 1) * cw + sa; a[1] = -2 * ((A - 1) + (A + 1) * cw); a[2] = (A + 1) + (A - 1) * cw - sa;
                    break;
                }
                case Kind::highShelf:
                {
                    const double sa = 2 * std::sqrt (A) * al;
                    b[0] = A * ((A + 1) + (A - 1) * cw + sa); b[1] = -2 * A * ((A - 1) + (A + 1) * cw); b[2] = A * ((A + 1) + (A - 1) * cw - sa);
                    a[0] = (A + 1) - (A - 1) * cw + sa; a[1] = 2 * ((A - 1) - (A + 1) * cw); a[2] = (A + 1) - (A - 1) * cw - sa;
                    break;
                }
            }

            Biquad r;
            r.b0 = b[0] / a[0]; r.b1 = b[1] / a[0]; r.b2 = b[2] / a[0]; r.a1 = a[1] / a[0]; r.a2 = a[2] / a[0];
            return r;
        }
    };

    struct BiquadState
    {
        double z1 = 0, z2 = 0;

        double run (const Biquad& c, double x)
        {
            const double y = c.b0 * x + z1;
            z1 = c.b1 * x - c.a1 * y + z2;
            z2 = c.b2 * x - c.a2 * y;
            return y;
        }
    };

    // One point of a band table: at knob value `at` dB the band uses this
    // corner (or a factor on the step frequency for the middle), Q and gain
    struct BandPoint { double at, hz, q, gainDb; };

    // Settings of the knobs
    struct Settings
    {
        double bassDb = 0, middleDb = 0, trebleDb = 0, pushDb = 0;
        int middleStep = 2;        // index into middleSteps()
    };

    inline const std::array<double, 6>& middleSteps()
    {
        static const std::array<double, 6> hz { 700.0, 1000.0, 1500.0, 2300.0, 3500.0, 5600.0 };
        return hz;
    }

    // Every fitted number in one place
    struct Tuning
    {
        // knob points -15, -9, -3, 3, 9, 15 dB
        std::array<BandPoint, 6> bass { { { -15, 109.49, 0.433773, -18.307 }, { -9, 75.9816, 0.47122, -11.4839 }, { -3, 64.0842, 0.524981, -4.0863 }, { 3, 65.0208, 0.477267, 4.1623 }, { 9, 86.0371, 0.443948, 11.6072 }, { 15, 109.344, 0.439614, 17.9753 } } };
        // a broad peak against the bass shelf (the shelf overshoots on one side)
        std::array<BandPoint, 6> bassBump { { { -15, 303.881, 0.498329, -0.040814 }, { -9, 374.191, 0.480389, 1.27362 }, { -3, 321.267, 0.506256, 0.446612 }, { 3, 223.504, 0.355039, -0.581623 }, { 9, 248.468, 0.406258, -1.88084 }, { 15, 302.763, 0.500164, -0.0248664 } } };
        std::array<BandPoint, 6> treble { { { -15, 5645.56, 0.46013, -16.3299 }, { -9, 7464.48, 0.513446, -9.91396 }, { -3, 13882.5, 0.535523, -6.92896 }, { 3, 13341.3, 0.476106, 4.92336 }, { 9, 8015.66, 0.485929, 10.193 }, { 15, 6069.66, 0.448966, 16.3786 } } };
        // knob points -8, -4, 4, 8 dB; hz is a factor on the step frequency
        std::array<BandPoint, 4> middle { { { -8, 0.9685, 0.710962, -7.92594 }, { -4, 1.00367, 0.34106, -3.96276 }, { 4, 1.00328, 0.445183, 3.96961 }, { 8, 1.00338, 0.876776, 7.97354 } } };
        std::array<double, 6> middleStepScale { 1.00812, 1.01657, 1.02152, 1.02546, 1.0388, 1.06415 };   // factor per step frequency

        double lowCutHz = 11.4783;
        double pushBack = 0.342976;     // share of a positive push taken off after the clipper
        double outDb = 0.214771;
        // clipper: polynomial bend, then limit and hardness per side
        double square = -0.0339215, cube = 0.0766737, fourth = 0.00222203, posLimit = 0.983638, posHard = 14.8944, negLimit = 0.725603, negHard = 8.21389;
        double negBendAt = 0.0502042, negBend = 0.0695953;   // early gentle bend of the negative side
        // fixed filters after the clipper
        double airHz = 9167.81, airQ = 1.15, airDb = 0.196906, topHz = 17411.1, topQ = 0.783595;
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    template <size_t N>
    BandPoint lookup (const std::array<BandPoint, N>& t, double v)
    {
        v = std::clamp (v, t.front().at, t.back().at);
        size_t i = 0;

        while (i + 2 < N && v > t[i + 1].at)
            ++i;

        const auto& a = t[i];
        const auto& b = t[i + 1];
        const double u = (v - a.at) / (b.at - a.at);
        auto lg = [u] (double x, double y) { return std::exp (std::log (x) + u * (std::log (y) - std::log (x))); };
        // the gain is interpolated as a share of the knob, so 0 dB stays flat
        const double share = a.gainDb / a.at + u * (b.gainDb / b.at - a.gainDb / a.at);
        return { v, lg (a.hz, b.hz), lg (a.q, b.q), share * v };
    }

    // The clipper curve: a polynomial bend (square, cube, fourth power), an
    // early gentle bend of the negative side, then a soft limit per side, u / (1 + (|u| / limit)^hard)^(1 / hard).
    // Tabulated once per tuning (the pow per sample would be costly).
    inline double shape (const Tuning& t, double x)
    {
        double u = x + t.square * x * x + t.cube * x * x * x + t.fourth * x * x * x * x;
        // the negative side bends early and gently (at most half the slope)
        if (const double over = -u - t.negBendAt; u < 0 && over > 0)
            u += t.negBend * over * over / (1.0 + 2.0 * t.negBend * over);

        const double a = std::abs (u);
        return u >= 0 ? u / std::pow (1.0 + std::pow (a / t.posLimit, t.posHard), 1.0 / t.posHard)
                      : u / std::pow (1.0 + std::pow (a / t.negLimit, t.negHard), 1.0 / t.negHard);
    }

    struct Curve
    {
        static constexpr double top = 8.0;
        static constexpr int size = 16384;
        std::array<float, 2 * size + 1> y {};

        void build (const Tuning& t)
        {
            for (int i = 0; i <= 2 * size; ++i)
                y[(size_t) i] = (float) shape (t, (i - size) * (top / size));
        }

        double operator() (double x) const
        {
            const double v = (std::clamp (x, -top, top - 1e-9) + top) * (size / top);
            const int i = (int) v;
            return y[(size_t) i] + (v - i) * (y[(size_t) i + 1] - y[(size_t) i]);
        }
    };

    // 8x oversampling: windowed-sinc FIR, 161 taps (centre 80) padded to 168;
    // up + down = 160 samples at 8x = 20 samples at the base rate. At 4x the
    // harmonics of a hard push with boosted treble folded back (a clearly
    // audible inharmonic rest at 5 kHz); 8x with this filter keeps them down.
    struct Oversampler
    {
        static constexpr int os = 8, length = 161, taps = 168, phaseTaps = taps / os, latency = (length - 1) / os;
        std::array<double, taps> fir {};

        Oversampler()
        {
            double sum = 0.0;

            for (int i = 0; i < length; ++i)
            {
                const double n = i - (length - 1) / 2.0, x = n / os;
                const double sinc = std::abs (x) < 1e-12 ? 1.0 : std::sin (pi * x * 0.95) / (pi * x * 0.95);
                const double r = 2.0 * i / (length - 1.0) - 1.0;
                fir[(size_t) i] = sinc * besselI0 (8.0 * std::sqrt (std::max (0.0, 1.0 - r * r))) / besselI0 (8.0);
                sum += fir[(size_t) i];
            }

            for (auto& f : fir)
                f *= os / sum;
        }

        static double besselI0 (double x)
        {
            double s = 1.0, t = 1.0;

            for (int k = 1; k < 30; ++k)
            {
                t *= (x / (2.0 * k)) * (x / (2.0 * k));
                s += t;
            }

            return s;
        }
    };

    class Processor
    {
    public:
        // The output lags the input by this many samples (the plugin reports it)
        static int latencySamples()       { return Oversampler::latency; }

        void prepare (double sampleRate, int numChannels)
        {
            rate = sampleRate;
            channels.assign ((size_t) std::max (0, numChannels), Channel {});
            dirty = true;
            const auto& t = tuning();
            curve.build (t);
        }

        void reset()
        {
            for (auto& c : channels)
                c = Channel {};
        }

        void setSettings (const Settings& s)
        {
            if (! dirty && s.bassDb == settings.bassDb && s.middleDb == settings.middleDb && s.trebleDb == settings.trebleDb
                && s.pushDb == settings.pushDb && s.middleStep == settings.middleStep)
                return;

            settings = s;
            dirty = false;
            const auto& t = tuning();
            using K = Biquad::Kind;
            const auto b = lookup (t.bass, s.bassDb);
            const auto bb = lookup (t.bassBump, s.bassDb);
            const auto m = lookup (t.middle, s.middleDb);
            const auto h = lookup (t.treble, s.trebleDb);
            const auto step = (size_t) std::clamp (s.middleStep, 0, 5);
            const double mHz = middleSteps()[step] * t.middleStepScale[step] * m.hz;
            bass = Biquad::make (K::lowShelf, rate, b.hz, b.q, b.gainDb);
            bump = Biquad::make (K::peak, rate, bb.hz, bb.q, bb.gainDb);
            middle = Biquad::make (K::peak, rate, mHz, m.q, m.gainDb);
            treble = Biquad::make (K::highShelf, rate, h.hz, h.q, h.gainDb);
            air = Biquad::make (K::peak, rate, t.airHz, t.airQ, t.airDb);
            top = Biquad::make (K::lowPass, rate, t.topHz, t.topQ);
            const double k = std::tan (pi * std::clamp (t.lowCutHz, 0.1, rate * 0.45) / rate);
            lowCutA = (1 - k) / (1 + k);
            lowCutG = 1 / (1 + k);
            pushGain = std::pow (10.0, s.pushDb / 20.0);
            outGain = std::pow (10.0, (t.outDb - std::max (0.0, s.pushDb) * t.pushBack) / 20.0);
        }

        void process (float* const* data, int numChannels, int numSamples)
        {
            const auto& fir = os.fir;
            constexpr int N = Oversampler::os, P = Oversampler::phaseTaps, T = Oversampler::taps;
            const int n = std::min (numChannels, (int) channels.size());

            for (int c = 0; c < n; ++c)
            {
                auto& ch = channels[(size_t) c];
                float* d = data[c];

                for (int i = 0; i < numSamples; ++i)
                {
                    // one-pole low cut (DC passes the clipper later)
                    const double x0 = d[i];
                    const double hp = lowCutG * (x0 - ch.lcX) + lowCutA * ch.lcY;
                    ch.lcX = x0; ch.lcY = hp;
                    double x = ch.s3.run (treble, ch.s2.run (middle, ch.s6.run (bump, ch.s1.run (bass, hp)))) * pushGain;

                    // up: the new sample into the history, eight phases out.
                    // Each history is stored twice in a row, so a window
                    // starting at pos is contiguous (no wrap in the loops).
                    ch.upPos = ch.upPos == 0 ? P - 1 : ch.upPos - 1;
                    ch.up[(size_t) ch.upPos] = ch.up[(size_t) (ch.upPos + P)] = x;
                    const double* up = ch.up.data() + ch.upPos;
                    double acc = 0.0;

                    for (int ph = 0; ph < N; ++ph)
                    {
                        double u = 0.0;

                        for (int k = 0; k < P; ++k)
                            u += fir[(size_t) (k * N + ph)] * up[k];

                        // down: shift the clipped 8x sample into the down history
                        ch.downPos = ch.downPos == 0 ? T - 1 : ch.downPos - 1;
                        ch.down[(size_t) ch.downPos] = ch.down[(size_t) (ch.downPos + T)] = curve (u);

                        // phase 0 sits on the input sample: up + down is a whole number of samples
                        if (ph == 0)
                        {
                            const double* down = ch.down.data() + ch.downPos;

                            for (int k = 0; k < T; ++k)
                                acc += fir[(size_t) k] * down[k];
                        }
                    }

                    double y = acc / N * outGain;
                    y = ch.s5.run (top, ch.s4.run (air, y));
                    d[i] = (float) y;
                }
            }
        }

    private:
        struct Channel
        {
            double lcX = 0, lcY = 0;
            BiquadState s1, s2, s3, s4, s5, s6;
            std::array<double, 2 * Oversampler::phaseTaps> up {};
            std::array<double, 2 * Oversampler::taps> down {};
            int upPos = 0, downPos = 0;
        };

        double rate = 44100.0;
        Settings settings;
        bool dirty = true;
        Oversampler os;
        Curve curve;
        std::vector<Channel> channels;
        Biquad bass, bump, middle, treble, air, top;
        double lowCutA = 0, lowCutG = 1, pushGain = 1, outGain = 1;
    };
}
