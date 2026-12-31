#pragma once

// Signal path of the built-in "Gravel" without engine or JUCE dependencies
// (the plugin in Gravel.cpp wraps it).
//
//   in -> 2x up -+-> low pass -> sample and hold -> steps -> drive curve -> low pass -> low cut -+-> blend -> 2x down -> out
//                +-> delay -----------------------------------------------------------------------+
//
// Sample and hold: a clock of its own at any rate, its edges fall between the
// samples. The value is read there (from the six samples around it), and every edge
// goes out as a band-limited step (table Edge), so the edges do not alias; what
// folds down is the reading itself, as meant.
// Wander gives every hold its own length: rate x (1 + 0.9 wander^2 u), u even
// in -1..1, left and right on their own.
//
// Steps: 2^(bits - 1) steps up to full scale. Contour bends them (a log curve
// before, its inverse behind), so quiet sounds get finer steps. Coarse turns the
// signal down before the steps and up again behind them: the steps grow by
// 2^(0.9 coarse (bits - 1)). Blur is noise before the steps. Without
// Zero Step the levels sit between the thresholds: there is no level at zero
// and the quietest sound becomes a square. Few bits are turned down a little.
// A gate keeps silence silent: below -80 dBFS (a peak falling 400 dB per
// second) the clock reads zero, without Blur.
//
// Drive curve: a parabola that ends flat at the clip point; more drive bends
// it further and takes a third of the added dB back.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace dawd::gravel
{
    struct Settings
    {
        double rate = 44100, wander = 0;            // Hz, 0..1
        double inFilter = 0, outFilter = 0;         // -1 = 50 Hz, 0 = half the rate, 1 = 22.05 kHz
        double bits = 16, coarse = 0, blur = 0;     // 2..16, 0..1, 0..1
        double contour = 0;                         // 0 = even steps .. 1 = fine steps for quiet sounds
        bool zeroStep = false;
        double lowCut = 5, driveDb = 0, blend = 1;  // Hz, 0..24, 0..1
    };

    static constexpr double topCutoff = 22050.0, bottomCutoff = 50.0;

    // Cutoff of In Filter / Out Filter in Hz: two even (log) ranges that meet at half the rate
    inline double filterHz (double knob, double rate)
    {
        const double mid = std::clamp (rate * 0.5, bottomCutoff, topCutoff);
        return knob < 0 ? mid * std::pow (bottomCutoff / mid, std::min (1.0, -knob))
                        : mid * std::pow (topCutoff / mid, std::min (1.0, knob));
    }

    // Everything between the reading of a value and the held level
    struct Steps
    {
        float curve = 0.1f, range = 0.07f;          // log2 (1 + range), range of the log curve
        double count = 32768, scale = 1, makeup = 1, noise = 0;
        bool zeroStep = false;
        double push = 1, bend = 0.05, level = 1;

        void set (const Settings& s)
        {
            static constexpr double levels[] { 0.6, 0.7, 0.75, 0.8, 0.85, 0.9, 0.95, 1.0 };       // 2..9 bits
            const int bits = std::clamp ((int) std::lround (s.bits), 2, 16);
            count = std::pow (2.0, bits - 1);
            scale = std::pow (count, 0.9 * std::clamp (s.coarse, 0.0, 1.0));
            makeup = levels[std::min (bits - 2, 7)];
            curve = (float) (0.1 + 7.9 * std::clamp (s.contour, 0.0, 1.0));
            range = std::exp2 (curve) - 1.0f;
            noise = 0.25 * s.blur * s.blur * scale / count;
            zeroStep = s.zeroStep;

            const double d = std::clamp (s.driveDb, 0.0, 24.0);
            push = std::pow (10.0, d / 20.0);
            level = std::pow (10.0, -d / 60.0);
            bend = 0.05 + 0.2 * d / 24.0;
        }

        double quantise (double x) const
        {
            const double w = std::log2 (1.0 + range * std::abs (x) / scale) / curve * count;
            const double n = zeroStep ? std::floor (w + 0.5) : std::floor (w) + 0.5;
            // float on purpose: at 16 bits with much Coarse its rounding is part of the levels
            const double y = (std::exp2 ((float) (curve * n / count)) - 1.0f) / range * scale;
            return x < 0 ? -y : y;
        }

        double drive (double x) const
        {
            const double u = std::clamp (x * push, -2.0, 2.0);
            return level * (u - bend * u * std::abs (u));
        }

        double operator() (double x) const     { return drive (makeup * quantise (x)); }
    };

    static constexpr double pi = 3.14159265358979323846;

    // Two poles of a low pass (state variable form: its state stays in
    // proportion when the cutoff jumps, so a stepped Rate does not thump)
    struct TwoPole
    {
        double a1 = 0, a2 = 0, a3 = 0, s1 = 0, s2 = 0;

        void lowPass (double hz, double q, double rate)
        {
            const double g = std::tan (pi * std::min (hz, 0.45 * rate) / rate);
            a1 = 1.0 / (1.0 + g * (g + 1.0 / q));  a2 = g * a1;  a3 = g * a2;
        }

        double run (double x)
        {
            const double d = x - s2, band = a1 * s1 + a2 * d, low = s2 + a2 * s1 + a3 * d;
            s1 = 2.0 * band - s1;
            s2 = 2.0 * low - s2;
            return low;
        }
    };

    struct LowPass4                                  // Butterworth, 24 dB per octave
    {
        TwoPole a, b;

        void set (double hz, double rate)           { a.lowPass (hz, 0.54119610, rate);  b.lowPass (hz, 1.30656296, rate); }
        double run (double x)                       { return b.run (a.run (x)); }
    };

    // A step without the partials that would fold down: windowed sinc,
    // integrated, averaged with itself one sample later (a soft top end)
    struct Edge
    {
        static constexpr int length = 10, fine = 32;                    // samples at the double rate, points per sample
        std::array<float, length * fine + 2> table {};

        Edge()
        {
            constexpr int sub = 8, span = 8 * fine * sub;               // the kernel: 8 samples wide
            std::vector<double> sum ((size_t) span + 1, 0.0);
            auto kernel = [] (double t)                                 // t in samples, -4..4
            {
                const double x = 0.95 * pi * t, w = std::max (0.0, 1.0 - t * t / 16.0);
                return (std::abs (x) < 1e-9 ? 1.0 : std::sin (x) / x) * bessel (6.0 * std::sqrt (w));
            };

            for (int i = 1; i <= span; ++i)
                sum[(size_t) i] = sum[(size_t) i - 1] + kernel ((i - 0.5) / (fine * sub) - 4.0);

            auto step = [&] (double t)
            {
                return sum[(size_t) std::clamp ((int) std::lround ((t + 4.0) * fine * sub), 0, span)] / sum.back();
            };

            for (size_t i = 0; i < table.size(); ++i)
            {
                const double t = (double) i / fine - 5.0;
                table[i] = (float) (0.5 * (step (t - 0.5) + step (t + 0.5)));
            }
        }

        double operator() (double t) const                              // t samples after the edge
        {
            const double p = t * fine;
            const auto i = (size_t) p;
            return table[i] + (p - (double) i) * (table[i + 1] - table[i]);
        }

        static double bessel (double x)
        {
            double sum = 1, term = 1;

            for (int k = 1; k < 25; ++k)
                sum += term *= x * x / (4.0 * k * k);

            return sum;
        }
    };

    class Processor
    {
    public:
        // Of the dry way, in whole samples: 7 up, 5.5 in the delay, 7.5 down
        static int latencySamples()                 { return 20; }

        void prepare (double newSampleRate, int numChannels)
        {
            sampleRate = newSampleRate;
            channels.assign ((size_t) std::max (0, numChannels), Channel {});
            reset();
        }

        void reset()
        {
            blend = -1;
            uint32_t seed = 0x2545f491u;

            for (auto& c : channels)
            {
                c = Channel {};
                c.random = seed;
                seed = seed * 1664525u + 1013904223u;
            }
        }

        // For tests: samples (at twice the rate) until the clock reads first,
        // and another random sequence
        void setClock (double position, uint32_t randomStart = 0)
        {
            for (auto& c : channels)
            {
                c.next = position;
                c.random ^= randomStart;
            }
        }

        void process (float* const* data, int numChannels, int numSamples, const Settings& s)
        {
            const double rate2 = 2.0 * sampleRate, rate = std::clamp (s.rate, 20.0, topCutoff * 2.0);
            const double k = std::tan (pi * std::clamp (s.lowCut, 1.0, 1000.0) / rate2);
            // a little slow, so the clock at 44.1 kHz never locks to the samples
            const Clock clock { rate2 / rate * (1.0 + 15.0e-6), 0.9 * s.wander * s.wander, 1.0 / (1.0 + k), (1.0 - k) / (1.0 + k), std::pow (10.0, -20.0 / rate2) };
            const int n = std::min (numChannels, (int) channels.size());
            steps.set (s);

            for (int ch = 0; ch < n; ++ch)
            {
                auto& c = channels[(size_t) ch];
                c.in.set (filterHz (s.inFilter, rate), rate2);
                c.out.set (filterHz (s.outFilter, rate), rate2);

                if (blend < 0)
                    c.blend = s.blend;

                for (int i = 0; i < numSamples; ++i)
                {
                    c.blend += (s.blend - c.blend) * std::min (1.0, 200.0 / sampleRate);
                    c.up.push (data[ch][i]);
                    c.down.push (wet (c, c.up.between(), clock));
                    c.down.push (wet (c, c.up.centred(), clock));
                    data[ch][i] = (float) c.down.filtered();
                }
            }

            blend = s.blend;
        }

    private:
        // Half band low pass, 31 taps at the double rate: 0.5 in the middle,
        // 16 taps next to it, zero in between
        static constexpr int half = 8, centre = 15, taps = 31, dryDelay = 11;
        static constexpr std::array<double, half> side { 0.62738, -0.18585, 0.08760, -0.04291, 0.01954, -0.00765, 0.00231, -0.00042 };

        struct Up
        {
            std::array<double, 4 * half> z {};      // written twice, a window is contiguous
            int pos = 0;

            void push (double x)
            {
                pos = pos == 0 ? 2 * half - 1 : pos - 1;
                z[(size_t) pos] = z[(size_t) (pos + 2 * half)] = x;
            }

            // Newest first: the value halfway between z[half - 1] and z[half], and the sample z[half - 1] after it
            double between() const
            {
                double sum = 0;

                for (int i = 0; i < half; ++i)
                    sum += side[(size_t) i] * (z[(size_t) (pos + half - 1 - i)] + z[(size_t) (pos + half + i)]);

                return sum;
            }

            double centred() const                  { return z[(size_t) (pos + half - 1)]; }
        };

        struct Down
        {
            std::array<double, 2 * taps> z {};
            int pos = 0;

            void push (double x)
            {
                pos = pos == 0 ? taps - 1 : pos - 1;
                z[(size_t) pos] = z[(size_t) (pos + taps)] = x;
            }

            double filtered() const
            {
                const double* m = z.data() + pos + centre;
                double sum = m[0];

                for (int i = 0; i < half; ++i)
                    sum += side[(size_t) i] * (m[2 * i + 1] + m[-2 * i - 1]);

                return 0.5 * sum;
            }
        };

        struct Clock { double hold, wander, cutGain, cutPole, fall; };
        static constexpr double silence = 1.0e-4;

        struct Channel
        {
            Up up;
            Down down;
            LowPass4 in, out;
            std::array<double, 6> read {};          // newest first
            double peak = 0;                        // of the input, for the gate
            double held = 0, next = 0;              // held level, samples at the double rate to the next edge
            std::array<double, 16> tail {};         // what the last edges still take from the held level
            size_t tailPos = 0;
            std::array<double, dryDelay + 1> dry {};
            double cutIn = 0, cutOut = 0, blend = 1;
            uint32_t random = 1;

            double even()                           // -1..1
            {
                random ^= random << 13;
                random ^= random >> 17;
                random ^= random << 5;
                return random * (2.0 / 4294967295.0) - 1.0;
            }

            double normal()                         // sum of even values, standard deviation 1
            {
                double sum = 0;

                for (int i = 0; i < 12; ++i)
                    sum += even();

                return 0.5 * sum;
            }
        };

        // The signal u (0..1) after z[3], between z[3] and z[2] (Lagrange, six points)
        static double between (const std::array<double, 6>& z, double u)
        {
            const double a = u + 2, b = u + 1, d = u - 1, e = u - 2, f = u - 3;
            return z[5] * b * u * d * e * f / -120.0 + z[4] * a * u * d * e * f / 24.0 + z[3] * a * b * d * e * f / -12.0
                 + z[2] * a * b * u * e * f / 12.0 + z[1] * a * b * u * d * f / -24.0 + z[0] * a * b * u * d * e / 120.0;
        }

        double wet (Channel& c, double x, const Clock& clock)
        {
            std::rotate (c.dry.begin(), c.dry.end() - 1, c.dry.end());
            c.dry[0] = x;
            std::rotate (c.read.begin(), c.read.end() - 1, c.read.end());
            c.read[0] = c.in.run (x);
            c.peak = std::max (std::abs (x), c.peak * clock.fall);
            const bool open = c.peak >= silence;

            while (c.next < 1.0)
            {
                double v = open ? between (c.read, c.next) : 0.0;

                if (steps.noise > 0 && open)
                    v += steps.noise * c.normal();

                const double value = v == 0 ? 0.0 : steps (v), height = value - c.held;
                c.held = value;

                if (height != 0)
                    for (int i = 0; i < Edge::length; ++i)
                        c.tail[(c.tailPos + (size_t) i) % c.tail.size()] += height * (edge (i + 1.0 - c.next) - 1.0);

                c.next += std::max (0.25, clock.wander > 0 ? clock.hold / (1.0 + clock.wander * c.even()) : clock.hold);
            }

            c.next -= 1.0;
            const double level = c.out.run (c.held + c.tail[c.tailPos]);
            c.tail[c.tailPos] = 0;
            c.tailPos = (c.tailPos + 1) % c.tail.size();
            const double y = clock.cutGain * (level - c.cutIn) + clock.cutPole * c.cutOut;
            c.cutIn = level;
            c.cutOut = std::abs (y) < 1.0e-20 ? 0.0 : y;
            return c.dry[dryDelay] + (y - c.dry[dryDelay]) * c.blend;
        }

        const Edge edge;
        Steps steps;
        std::vector<Channel> channels;
        double sampleRate = 44100, blend = -1;
    };
}
