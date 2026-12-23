#pragma once

// Signal path of the built-in "Relay" (early digital delay with a variable
// clock) without engine or JUCE dependencies (the plugin in Relay.cpp wraps
// it; an offline harness can run it on raw samples).
//
//   in -> converter colour -+-> Push -> + -> converter stage -> band filter -> sampler
//                           |           ^                                            |
//                           |           |                              memory, written and read
//                           |           |                                at the same clock
//                           |           |                                            |
//                           |           +-- Repeats, low pass <-- band filter <-- staircase
//                           |                                          |
//                           +------------> Blend <---- level back -----+
//                                            |
//                          converter stage, colour -> out
//
// The memory holds up to 511 ms at 32 kHz. Range divides its clock by 1, 2, 4
// or 8: the same memory lasts longer, and the band filters in front and
// behind close with it. Clock speeds it up to twice that rate. What is
// already in the memory plays at the new clock, so it changes pitch. The
// filters are not steep enough to keep everything out that the clock folds
// down, and the staircase leaves images above: both belong to the sound. The
// converter stage limits and gets duller with the level; it comes twice, so a
// loud dry signal goes through it too.
// Everything but the memory runs at twice the sample rate.

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

#include "FilterCore.h"

namespace dawd::relay
{
    constexpr double pi = 3.14159265358979323846;

    // Settings of the knobs
    struct Settings
    {
        double delayMs = 113.0;    // at Clock 1 and Range 1
        double clock = 1.0;        // 1 .. 2: speed of the memory clock
        int range = 0;             // 0 .. 3: clock divided by 1, 2, 4, 8
        double pushDb = 0.0;       // into the clipper; two thirds of it stay as level
        double repeats = 0.0;      // 1 = every repeat as loud as the one before
        double blend = 0.5;        // 0 dry .. 1 delay
    };

    constexpr double maxDelayMs = 511.0, clockHz = 32000.0;

    struct Section { double pole, q, zero; };          // as a share of the band
    struct Bell { double hz, db, q; };

    // Band filters of one range; the band is 12 kHz / divider
    struct Band
    {
        double divider;
        std::array<Section, 3> front, back;
        double backPole;
    };

    // A converter stage: hard limit, then a low pass that closes with the
    // level: share kept per sample at 44.1 kHz = slope * level ^ bend
    struct Soft
    {
        double slope, bend, attackMs, releaseMs, limitUp, limitDown, knee;
    };

    // Every measured or fitted number in one place
    struct Tuning
    {
        std::array<Band, 4> bands { {
            { 1.0, { { { 1.0702, 30.0000, 1.1788 }, { 0.7856, 2.8884, 1.0784 }, { 1.0005, 10.0788, 1.3540 } } },
                   { { { 1.5709, 0.4417, 3.6756 }, { 1.5167, 1.0025, 1.7017 }, { 1.0019, 13.9286, 1.0755 } } }, 5.0008 },
            { 2.0, { { { 0.9947, 25.1025, 1.1303 }, { 0.8046, 2.7105, 1.3103 }, { 1.0750, 11.9227, 1.0859 } } },
                   { { { 1.1032, 0.3108, 20.3465 }, { 1.0609, 1.6742, 1.7236 }, { 1.0630, 5.8854, 1.1237 } } }, 7.3308 },
            { 4.0, { { { 1.1584, 5.9368, 1.4286 }, { 0.7910, 2.8427, 1.1348 }, { 0.9987, 29.4613, 1.1052 } } },
                   { { { 1.2952, 0.3000, 3.9384 }, { 1.6000, 0.4410, 1.4606 }, { 0.9730, 5.8220, 1.4606 } } }, 19.6573 },
            { 8.0, { { { 1.2037, 30.0000, 1.2570 }, { 0.7697, 2.7965, 1.1039 }, { 1.0010, 28.8978, 1.4503 } } },
                   { { { 1.0583, 0.3084, 3.9174 }, { 1.6000, 0.5266, 1.5689 }, { 0.9608, 7.5293, 1.1832 } } }, 3.2897 } } };

        double frontPoleHz = 4947.0, backPoleHz = 8515.0;       // fixed, for every range
        Section inCorner { 27017.3, 6.0, 30071.1 }, outCorner { 16488.2, 0.7308, 27753.7 };   // in Hz
        std::array<Bell, 3> bells { { { 10416.7, 1.4194, 0.4615 }, { 8884.4, -1.9979, 1.4645 }, { 17643.9, -0.3711, 0.2856 } } };
        double colourDb = -0.4294;

        Soft stage { 0.8036, 1.6947, 0.0129, 1.0121, 0.9282, 0.915, 0.0863 };   // in front of the memory and once more at the output

        double loopHz = 4200.0;                // low pass on the way back
        double loopMs = 0.64;                   // extra time on the way back
        double glideSeconds = 0.25;            // a new Delay is reached like a tape speed change
        double levelMs = 2.0;                  // Blend, Repeats and level changes
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }

    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0, s1 = 0.0, s2 = 0.0;

        double process (double x)
        {
            const double y = b0 * x + s1;
            s1 = b1 * x - a1 * y + s2;
            s2 = b2 * x - a2 * y;
            return y;
        }

        void reset() { s1 = s2 = 0.0; }

        void set (double n0, double n1, double n2, double d0, double d1, double d2)
        {
            b0 = n0 / d0;
            b1 = n1 / d0;
            b2 = n2 / d0;
            a1 = d1 / d0;
            a2 = d2 / d0;
        }

        // Low pass with a zero above the corner
        void setLowPass (const Section& s, double scale, double rate)
        {
            const double k = std::tan (pi * std::min (s.pole * scale / rate, 0.49));
            const double z = k / std::tan (pi * std::min (s.zero * scale / rate, 0.495)), zz = z * z;
            set (k * k + zz, 2.0 * (k * k - zz), k * k + zz, k * k + k / s.q + 1.0, 2.0 * (k * k - 1.0), k * k - k / s.q + 1.0);
        }

        void setPole (double hz, double rate)
        {
            const double k = std::tan (pi * std::min (hz / rate, 0.49));
            set (k, k, 0.0, k + 1.0, k - 1.0, 0.0);
        }

        void setBell (const Bell& b, double rate)
        {
            const double k = std::tan (pi * std::min (b.hz / rate, 0.49)), a = std::pow (10.0, b.db / 40.0);
            set (1.0 + k * a / b.q + k * k, 2.0 * (k * k - 1.0), 1.0 - k * a / b.q + k * k,
                 1.0 + k / (a * b.q) + k * k, 2.0 * (k * k - 1.0), 1.0 - k / (a * b.q) + k * k);
        }
    };

    // A step of the staircase between two samples, without the part above
    // half the rate: what has to be added to a plain step at sample j after it
    class Step
    {
    public:
        static constexpr int half = 8, length = 2 * half;

        static double at (double t)            // t in samples, 0 .. length
        {
            static const Step table;
            const double p = t * fine;
            const int i = std::min ((int) p, length * fine - 1);
            return table.values[(size_t) i] + (p - i) * (table.values[(size_t) i + 1] - table.values[(size_t) i]);
        }

    private:
        static constexpr int fine = 64;
        std::array<double, (size_t) (length * fine + 1)> values {};

        Step()
        {
            constexpr double corner = 0.43, beta = 8.0;
            const auto bessel = [] (double x) {
                double sum = 1.0, term = 1.0;

                for (int k = 1; k < 40; ++k)
                    sum += (term *= x * x / (4.0 * k * k));

                return sum;
            };
            const auto kernel = [&] (double t) {
                const double r = t / half, a = 2.0 * corner * pi * t;
                return (std::abs (a) < 1.0e-9 ? 1.0 : std::sin (a) / a) * bessel (beta * std::sqrt (std::max (0.0, 1.0 - r * r)));
            };
            double sum = 0.0;

            for (size_t i = 1; i < values.size(); ++i)
                values[i] = (sum += kernel ((i - 0.5) / fine - half));

            for (auto& v : values)
                v = v / sum - 1.0;
        }
    };

    class Softener
    {
    public:
        void prepare (const Soft& soft, double rate)
        {
            t = soft;
            const auto keep = [rate] (double ms) { return std::exp (-1000.0 / (ms * rate)); };
            attack = keep (t.attackMs);
            release = keep (t.releaseMs);
            samplesPerUnit = rate / 44100.0;
            reset();
        }

        void reset() { level = y = 0.0; }

        double process (double x)
        {
            x = limit (x);
            const double now = std::abs (x);
            level = now + (level - now) * (now > level ? attack : release);
            const double p = std::min (t.slope * std::pow (level, t.bend), 0.95);
            const double time = p / (1.0 - p) * samplesPerUnit;
            return y = x + (y - x) * time / (1.0 + time);
        }

    private:
        double limit (double x) const
        {
            const double top = x > 0.0 ? t.limitUp : t.limitDown, a = std::abs (x), from = top - t.knee;

            if (a <= from)
                return x;

            const double over = std::min ((a - from) / (2.0 * t.knee), 1.0);
            return std::copysign (from + 2.0 * t.knee * (over - 0.5 * over * over), x);
        }

        Soft t {};
        double release = 0.0, attack = 0.0, samplesPerUnit = 2.0, level = 0.0, y = 0.0;
    };

    // The delay itself at twice the sample rate, with its way back
    class Memory
    {
    public:
        static constexpr int latency = 2 + Step::half;     // samples until a value read at once comes out

        void prepare (double r)
        {
            rate = r;
            samples.assign ((size_t) size, 0.0);
            loop.assign ((size_t) std::max (1, (int) std::lround (tuning().loopMs * 0.001 * rate)), 0.0);
            softener.prepare (tuning().stage, rate);
            frontPole.setPole (tuning().frontPoleHz, rate);
            backPole.setPole (tuning().backPoleHz, rate);
            loopPole.setPole (tuning().loopHz, rate);
            range = -1;
            reset();
        }

        void reset()
        {
            std::fill (samples.begin(), samples.end(), 0.0);
            std::fill (loop.begin(), loop.end(), 0.0);
            recent.fill (0.0);
            edges.fill (0.0);
            softener.reset();

            for (auto* b : { &frontPole, &backPole, &loopPole, &rangePole })
                b->reset();

            for (auto* s : { &front, &back })
                for (auto& b : *s)
                    b.reset();

            write = loopPos = edgePos = 0;
            phase = held = 0.0;
            distance = -1.0;
        }

        void set (const Settings& s)
        {
            if (s.range != range)
            {
                range = s.range;
                const auto& b = tuning().bands[(size_t) range];
                const double band = 12000.0 / b.divider;

                for (size_t i = 0; i < front.size(); ++i)
                {
                    front[i].setLowPass (b.front[i], band, rate);
                    back[i].setLowPass (b.back[i], band, rate);
                }

                rangePole.setPole (b.backPole * band, rate);
            }

            const double clock = clockHz * s.clock / tuning().bands[(size_t) range].divider;
            step = clock / rate;
            target = std::round (std::clamp (s.delayMs, 0.0, maxDelayMs) * clockHz / 1000.0);
            slide = 1.0 - std::exp (-1.0 / (tuning().glideSeconds * clock));

            if (distance < 0.0)
                distance = target;
        }

        double process (double x, double repeats)
        {
            double u = softener.process (x + repeats * loop[(size_t) loopPos]);

            for (auto& b : front)
                u = b.process (u);

            for (size_t i = recent.size() - 1; i > 0; --i)
                recent[i] = recent[i - 1];

            recent[0] = frontPole.process (u);

            for (phase += step; phase >= 1.0;)
            {
                phase -= 1.0;
                tick (phase / step);
            }

            double y = held + edges[(size_t) edgePos];
            edges[(size_t) edgePos] = 0.0;
            edgePos = (edgePos + 1) % Step::length;

            for (auto& b : back)
                y = b.process (y);

            y = backPole.process (rangePole.process (y));
            loop[(size_t) loopPos] = loopPole.process (y);
            loopPos = (loopPos + 1) % (int) loop.size();
            return y;
        }

    private:
        static constexpr int size = 1 << 14;   // 512 ms

        // One tick of the clock, `ago` samples (0 .. 1) before the newest one
        void tick (double ago)
        {
            samples[(size_t) write] = valueAt (2.0 + ago);

            if (std::abs (target - distance) < 0.02)
                distance = target;
            else
                distance += (target - distance) * slide;

            const int whole = (int) distance;
            const double part = distance - whole;
            double v = samples[(size_t) ((write - whole) & (size - 1))];

            if (part > 0.0)
                v += part * (samples[(size_t) ((write - std::min (whole + 1, size - 1)) & (size - 1))] - v);

            write = (write + 1) & (size - 1);

            for (int j = 0; j < Step::length; ++j)
                edges[(size_t) ((edgePos + j) % Step::length)] += (v - held) * Step::at (j + ago);

            held = v;
        }

        // Curve through six samples, read between the third and the fourth
        double valueAt (double t) const
        {
            double sum = 0.0;

            for (int i = 0; i < 6; ++i)
            {
                double w = 1.0;

                for (int k = 0; k < 6; ++k)
                    if (k != i)
                        w *= (t - k) / (i - k);

                sum += w * recent[(size_t) i];
            }

            return sum;
        }

        double rate = 88200.0, step = 0.0, phase = 0.0, held = 0.0, distance = -1.0, target = 0.0, slide = 1.0;
        int range = -1, write = 0, loopPos = 0, edgePos = 0;
        std::vector<double> samples, loop;
        std::array<double, 6> recent {};
        std::array<double, (size_t) Step::length> edges {};
        std::array<Biquad, 3> front, back;
        Biquad frontPole, backPole, loopPole, rangePole;
        Softener softener;
    };

    class Processor
    {
    public:
        static constexpr int latencySamples = filter::Oversampler::latencySamples + Memory::latency / 2;

        void prepare (double sampleRate, int numChannels)
        {
            rate = sampleRate;
            channels.assign ((size_t) std::max (1, numChannels), {});

            for (auto& c : channels)
            {
                c.memory.prepare (2.0 * rate);
                c.softener.prepare (tuning().stage, 2.0 * rate);
                c.in[0].setLowPass (tuning().inCorner, 1.0, 2.0 * rate);
                c.out.setLowPass (tuning().outCorner, 1.0, 2.0 * rate);

                for (size_t i = 0; i < tuning().bells.size(); ++i)
                    c.in[i + 1].setBell (tuning().bells[i], 2.0 * rate);
            }

            fresh = true;
        }

        void reset()
        {
            for (auto& c : channels)
            {
                c.memory.reset();
                c.softener.reset();
                c.oversampler.reset();
                c.dry.fill (0.0);
                c.out.reset();

                for (auto& b : c.in)
                    b.reset();
            }

            dryPos = 0;
            fresh = true;
        }

        void setSettings (const Settings& s)
        {
            settings = s;
            settings.range = std::clamp (s.range, 0, 3);
            settings.clock = std::clamp (s.clock, 1.0, 2.0);
            settings.blend = std::clamp (s.blend, 0.0, 1.0);
        }

        // In place; at most as many channels as prepared
        void process (float* const* data, int numChannels, int numSamples)
        {
            const int chans = std::min (numChannels, (int) channels.size());
            const Levels goal { dbToGain (settings.pushDb), dbToGain (-settings.pushDb / 3.0) * settings.blend, 1.0 - settings.blend, settings.repeats };
            const double colour = dbToGain (tuning().colourDb), slide = 1.0 - std::exp (-1000.0 / (tuning().levelMs * rate));

            if (std::exchange (fresh, false))
                now = goal;

            for (auto& c : channels)
                c.memory.set (settings);

            for (int i = 0; i < numSamples; ++i)
            {
                now.slide (goal, slide);
                int pos = dryPos;

                for (int c = 0; c < chans; ++c)
                {
                    auto& st = channels[(size_t) c];
                    pos = dryPos;
                    data[c][i] = (float) st.oversampler.process (data[c][i] * colour, [&] (double u) {
                        for (auto& b : st.in)
                            u = b.process (u);

                        const double wet = st.memory.process (u * now.push, now.repeats);
                        const double dry = std::exchange (st.dry[(size_t) pos], u);
                        pos = (pos + 1) % Memory::latency;
                        return st.out.process (st.softener.process (now.wet * wet + now.dry * dry));
                    });
                }

                dryPos = pos;
            }
        }

    private:
        struct Levels
        {
            double push = 1.0, wet = 0.0, dry = 1.0, repeats = 0.0;

            void slide (const Levels& to, double amount)
            {
                push += (to.push - push) * amount;
                wet += (to.wet - wet) * amount;
                dry += (to.dry - dry) * amount;
                repeats += (to.repeats - repeats) * amount;
            }
        };

        struct Channel
        {
            filter::Oversampler oversampler;
            std::array<Biquad, 4> in;
            Biquad out;
            Softener softener;
            Memory memory;
            std::array<double, (size_t) Memory::latency> dry {};
        };

        double rate = 44100.0;
        int dryPos = 0;
        bool fresh = true;
        Settings settings;
        Levels now;
        std::vector<Channel> channels;
    };
}
