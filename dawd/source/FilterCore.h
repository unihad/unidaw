#pragma once

// Resonant filter without engine or JUCE dependencies, for the built-in
// filter effects: low pass, band pass, high pass and notch with 2, 4, 6 or
// 8 poles, resonance up to self-oscillation, and the 2x oversampling around
// it, plus the soft saturation in front of and behind it.
//
// The filter is a chain of equal second-order sections at twice the sample
// rate (bilinear transform, tuned so the corner sits exactly on the
// frequency). The output of each section is limited at full scale inside its
// own feedback path: that is what holds a self-oscillating filter at a
// steady level, bends its pitch a little and makes the odd harmonics. The
// signal goes in with 24 dB of headroom and gets them back at the end.
//
// Resonance is the height of the peak in dB above the pass band. Up to
// 30 dB the sections share it evenly, above that one section takes the rest.
// The pass band sinks by half of it, 24 dB at most.

#include <algorithm>
#include <array>
#include <cmath>

namespace dawd::filter
{
    constexpr double pi = 3.14159265358979323846;

    enum class Shape { lowPass, bandPass, highPass, notch };

    constexpr double maxResonanceDb = 180.0;
    constexpr double headroomDb = 24.0;
    constexpr double evenResonanceDb = 30.0;

    inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }

    // Damping (1 / Q) of a section for a peak of `db`. The peak of a low or
    // high pass is a little higher than its Q; band pass and notch take Q as is.
    inline double dampingFor (Shape shape, double db)
    {
        // above this the section starts to oscillate, at full strength 41 dB later
        constexpr double startDb = 112.0, fullDb = 153.0, strongest = 0.005;

        if (db > startDb)
            return -strongest * std::sin (pi / 2.0 * std::min (1.0, (db - startDb) / (fullDb - startDb)));

        if (shape == Shape::bandPass || shape == Shape::notch)
            return dbToGain (-db);

        const double p = std::pow (10.0, std::max (0.0, db) / 10.0);
        return 1.0 / std::sqrt ((p + std::sqrt (std::max (0.0, p * p - p))) / 2.0);
    }

    // One channel of the filter; runs at the oversampled rate
    class Filter
    {
    public:
        void prepare (double oversampledRate)
        {
            rate = oversampledRate;
            reset();
        }

        void reset()
        {
            for (auto& s : sections)
                s = {};

            fresh = true;
        }

        // poles: 2, 4, 6 or 8. The filter slides to the new setting within
        // `steps` calls of process(): jumps of the setting alone would ring.
        void set (Shape shape, int poles, double hz, double resonanceDb, int steps)
        {
            const int n = std::clamp (poles / 2, 1, (int) sections.size());

            for (int i = count; i < n; ++i)   // sections that come in start from silence
                sections[(size_t) i] = {};

            count = n;
            const double res = std::clamp (resonanceDb, 0.0, maxResonanceDb);
            const double share = std::min (res, n > 1 ? evenResonanceDb : res) / n, first = share + (n > 1 ? std::max (0.0, res - evenResonanceDb) : 0.0);
            const double g = std::tan (pi * std::clamp (hz / rate, 1.0e-5, 0.49));
            goal.gain = dbToGain (shape == Shape::notch ? headroomDb : headroomDb - std::min (headroomDb, 0.5 * n * first));
            goal.first = coefsFor (shape, g, dampingFor (shape, first), first);
            goal.other = n > 1 ? coefsFor (shape, g, dampingFor (shape, share), share) : goal.first;

            if (fresh || steps < 1)
                now = goal;

            fresh = false;
            left = std::max (1, steps);
        }

        double process (double x)
        {
            if (left > 0)
            {
                const double f = 1.0 / left--;
                now.gain += (goal.gain - now.gain) * f;
                now.first.slide (goal.first, f);
                now.other.slide (goal.other, f);
            }

            x *= inputGain;

            for (int i = 0; i < count; ++i)
            {
                auto& s = sections[(size_t) i];
                const auto& c = i == 0 ? now.first : now.other;
                const double y = std::clamp (c.b0 * x + c.b1 * s.x1 + c.b2 * s.x2 - c.a1 * s.y1 - c.a2 * s.y2, -1.0, 1.0);
                s.x2 = s.x1;
                s.x1 = x;
                s.y2 = s.y1;
                s.y1 = y;
                x = y;
            }

            return x * now.gain;
        }

    private:
        struct Coefs
        {
            double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;

            void slide (const Coefs& to, double f)
            {
                b0 += (to.b0 - b0) * f;
                b1 += (to.b1 - b1) * f;
                b2 += (to.b2 - b2) * f;
                a1 += (to.a1 - a1) * f;
                a2 += (to.a2 - a2) * f;
            }
        };

        struct Setting { double gain = 1.0; Coefs first, other; };
        struct Section { double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0; };

        static Coefs coefsFor (Shape shape, double g, double k, double peakDb)
        {
            const double d = 1.0 / (1.0 + k * g + g * g), a1 = 2.0 * (g * g - 1.0) * d, a2 = (1.0 - k * g + g * g) * d;

            switch (shape)
            {
                case Shape::lowPass:   return { g * g * d, 2.0 * g * g * d, g * g * d, a1, a2 };
                case Shape::highPass:  return { d, -2.0 * d, d, a1, a2 };
                case Shape::notch:     return { (1.0 + g * g) * d, a1, (1.0 + g * g) * d, a1, a2 };
                case Shape::bandPass:  break;
            }

            // peak gain 10^(peak / 20); flat skirts near self-oscillation
            const double b = std::min (1.0, k > 0.0 ? k * dbToGain (peakDb) : 1.0) * g * d;
            return { b, 0.0, -b, a1, a2 };
        }

        static constexpr double inputGain = 0.06309573444801933;   // -24 dB
        double rate = 88200.0;
        int count = 1, left = 0;
        bool fresh = true;
        Setting now, goal;
        std::array<Section, 4> sections {};
    };

    // 2x up and down around process(): symmetric filters that together are
    // flat within 0.4 dB to 17 kHz and roll off above. Delay: 22.75 samples,
    // or 23.25 with late (the output then comes from the first of the two
    // oversampled samples instead of the second).
    class Oversampler
    {
    public:
        static constexpr int latencySamples = 23;

        void reset() { *this = {}; }

        // work (x) runs twice per sample
        template <typename Work>
        double process (double x, Work&& work, bool late = false)
        {
            for (int i = half - 1; i > 0; --i)
                in[(size_t) i] = in[(size_t) (i - 1)];

            in[0] = x;
            double y = 0.0;

            for (int p = 0; p < 2; ++p)
            {
                double u = 0.0;

                for (int k = 0; k < half; ++k)
                    u += up (2 * k + p) * in[(size_t) k];

                for (int i = taps - 1; i > 0; --i)
                    out[(size_t) i] = out[(size_t) (i - 1)];

                out[0] = work (2.0 * u);

                if (p == (late ? 0 : 1))
                {
                    y = downFir[half - 1] * out[half - 1];

                    for (int k = 0; k < half - 1; ++k)
                        y += downFir[(size_t) k] * (out[(size_t) k] + out[(size_t) (taps - 1 - k)]);
                }
            }

            return y;
        }

    private:
        static constexpr int half = 24, taps = 47;   // up: 48 taps, down: 47

        static double up (int i) { return upFir[(size_t) (i < half ? i : 2 * half - 1 - i)]; }

        // first half of each, the second is the mirror
        static constexpr std::array<double, half> upFir {
            -0.0005375132, 0.001007671, -0.00007589007, -0.001411529, 0.0007111162, 0.001606018, -0.001828268, -0.002437185,
            0.001874791, 0.002542999, -0.00113914, -0.001883533, -0.0008528922, 0.0003220141, 0.004565641, 0.0001058485,
            -0.01795433, -0.01073163, 0.03382967, 0.02885209, -0.06365615, -0.07345003, 0.1570117, 0.4428711 };
        static constexpr std::array<double, half> downFir {
            -0.0002470051, 0.0009160219, -0.0008127523, -0.000731982, 0.001528352, 0.0002083476, -0.002766028, -0.000548587,
            0.002919906, 0.0008952345, -0.00193819, -0.001456833, -0.0006576894, 0.002549198, 0.00464946, -0.008996271,
            -0.02048537, 0.0106885, 0.0441568, -0.01277482, -0.0942235, 0.01424248, 0.317107, 0.4903764 };

        std::array<double, half> in {};
        std::array<double, taps> out {};
    };

    // Sound of the stages: a sum of two shifted tanh curves
    enum class Color { clean, warm, soft };

    struct Curve
    {
        double a1, b1, c1, a2, b2, c2;

        double at (double x) const { return a1 * (std::tanh ((x + b1) / c1) - std::tanh (b1 / c1)) + a2 * (std::tanh ((x + b2) / c2) - std::tanh (b2 / c2)); }
    };

    inline Curve curveOf (Color color)
    {
        if (color == Color::soft)
            return { 0.5903, 0.0544, 0.6414, 0.0826, 0.388, 0.3554 };

        return { 0.5314, 0.0167, 0.6201, 0.1326, 0.3928, 0.4006 };
    }

    // One stage; the second one in a path is flipped, so the even harmonics
    // of both work against each other. A 5 Hz high pass takes the offset out.
    class Stage
    {
    public:
        void prepare (double sampleRate, bool isFlipped)
        {
            sign = isFlipped ? -1.0 : 1.0;
            const double w = std::tan (pi * 5.0 / sampleRate);
            b = 1.0 / (1.0 + w);
            a = (1.0 - w) / (1.0 + w);
            reset();
        }

        void reset() { x1 = y1 = 0.0; }

        double process (Color color, double x)
        {
            if (color == Color::clean)
                return x;

            const double v = sign * curveOf (color).at (sign * x);
            y1 = b * (v - x1) + a * y1;
            x1 = v;
            return y1;
        }

    private:
        double sign = 1.0, a = 1.0, b = 1.0, x1 = 0.0, y1 = 0.0;
    };

    // Output limit at full scale with a narrow knee
    inline double clip (double u)
    {
        constexpr double hard = 84.0;
        const double a = std::abs (u);
        return a < 0.8 ? u : u / std::pow (1.0 + std::pow (a, hard), 1.0 / hard);
    }
}
