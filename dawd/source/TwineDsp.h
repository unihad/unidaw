#pragma once

// "Twine", a pair of analog-style oscillators for the modular synth, without
// engine or JUCE code. One Pair per voice; it runs at the oversampled rate of
// the voice.
//
//   first   triangle, saw, pulse, noise
//   second  sine, triangle, saw, pulse
//
// Any number of waves of one oscillator sound at once; the result is their
// mean, so a mix is not louder than one wave. All of them read the same turn:
// the saw rises, the pulse starts with its low part (Width), the triangle
// starts at its foot. Shape is the character of both:
//   straight  the waves as drawn
//   chipped   the triangle drops a step at its top
//   warm      the mix of each oscillator bends through a soft limit; a triangle
//             comes close to a sine, and one more wave changes the others
//
// Between the two: the first moves the pitch of the second (fm, in octaves, up
// to four each way) and restarts it (sync). Fm takes the waves before the soft
// limit, and a moment later than they sound, which gives sync with fm its tone.
// Mix goes from the first to the second.
//
// Each jump and sharp bend is found exactly between two samples and
// band-limited over the eight samples around it (Edge). The output is `delay`
// samples late. A pulse off the middle carries a constant part, also through
// the soft limit; the filter behind has to take it away.
//
// The voice passes both pitches as turns per sample. Widths, mix and fm are the
// places for modulation (knob + depth * source).

#include "BandLimitedEdge.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace dawd::twine
{
    enum class Shape { straight, warm, chipped };

    struct Settings
    {
        struct First { bool triangle = false, saw = true, pulse = false, noise = false; double width = 0.5; };
        struct Second { bool sine = false, triangle = false, saw = true, pulse = false; double width = 0.5; };

        First first;
        Second second;         // width: 0 (a needle down) ... 0.5 (a square) ... 1 (silent)
        Shape shape = Shape::straight;
        double mix = 0.0;      // 0 = first, 1 = second
        double fm = 0.0;       // 0 ... 1
        bool sync = false;
    };

    struct Tuning
    {
        static constexpr double level = 2.0;                  // of one oscillator alone
        static constexpr double middle = 0.8284271247461903;  // crossfade: both at 0.707 in the middle
        static constexpr double narrowest = 0.005;            // low part of a turn at width 0
        static constexpr double chip = 0.2;                   // step at the top of the chipped triangle
        // the soft limit: height * tanh (slope * x + cube * x^3)
        static constexpr double height = 0.701, slope = 1.7738, cube = 0.2459;
        static constexpr double noise = 2.0;                  // peak at a rate of 88.2 kHz
        static constexpr double fmOctaves = 4.0;
        static constexpr double fmLate = 32.0 / 44100.0;      // seconds
    };

    // tanh within 0.0001, much cheaper
    inline double limit (double x)
    {
        x = std::clamp (x, -4.9, 4.9);
        const double q = x * x;
        return x * (135135.0 + q * (17325.0 + q * (378.0 + q))) / (135135.0 + q * (62370.0 + q * (3150.0 + q * 28.0)));
    }

    using Edge = BandLimitedEdge;

    class Pair
    {
    public:
        static constexpr int delay = Edge::reach;

        // Another seed per voice
        void prepare (double rate, uint32_t seed)
        {
            *this = {};
            random = seed != 0 ? seed : 1;
            noiseScale = Tuning::noise * std::sqrt (rate / 88200.0);
            late = std::clamp ((int) std::lround (Tuning::fmLate * rate) - delay, 1, (int) past.size() - 1);
        }

        // In turns. Both run on freely between notes
        void setPhases (double first, double second)
        {
            one.start (first - std::floor (first));
            two.start (second - std::floor (second));
        }

        // Mix and fm slide over the next `steps` samples; the rest holds until the next call
        void set (const Settings& s, int steps)
        {
            noisy = s.first.noise;
            one.set (false, s.first.triangle, s.first.saw, s.first.pulse, noisy, s.first.width);
            two.set (s.second.sine, s.second.triangle, s.second.saw, s.second.pulse, false, s.second.width);
            shape = s.shape;
            sync = s.sync;

            const auto fade = [] (double x) { return Tuning::level * x * (1.0 + Tuning::middle * (1.0 - x)); };
            const double mix = std::clamp (s.mix, 0.0, 1.0);
            const std::array<double, 3> goal { fade (1.0 - mix), fade (mix), Tuning::fmOctaves * std::clamp (s.fm, 0.0, 1.0) };

            if (fresh)
            {
                now = goal;
                one.start (one.at);   // the pulses know their width only now
                two.start (two.at);
            }

            fresh = false;
            left = std::max (steps, 1);

            for (size_t i = 0; i < goal.size(); ++i)
                slide[i] = (goal[i] - now[i]) / left;
        }

        // Turns per sample, 0 ... 0.45. They may change with every call
        double next (double step1, double step2)
        {
            if (left > 0)
            {
                --left;

                for (size_t i = 0; i < now.size(); ++i)
                    now[i] += slide[i];
            }

            const double noise = noisy ? one.share * hiss() : 0.0;

            if (now[2] > 0.0)
            {
                const double wave = past[(size_t) ((place + (int) past.size() - late) % (int) past.size())];
                step2 = std::min (step2 * std::exp2 (now[2] * (wave + noise)), 0.45);
            }

            double rest = 1.0;   // of this sample

            // every edge on the way, in order
            for (;;)
            {
                const double wait1 = one.wait (step1), wait2 = two.wait (step2), wait = std::min (wait1, wait2);

                if (! (wait <= rest))
                    break;

                one.at += wait * step1;
                two.at += wait * step2;
                rest -= wait;

                if (wait1 <= wait2)
                {
                    const auto old = heard (one, step1, noise);
                    const double plain = one.value (shape), plainSlope = one.slope (shape, step1);
                    const bool turned = one.pass();
                    join (lines[0], old, heard (one, step1, noise), rest);
                    edges->add (straight, one.value (shape) - plain, one.slope (shape, step1) - plainSlope, rest);

                    if (turned && sync)
                    {
                        const auto before = heard (two, step2, 0.0);
                        two.start (0.0);
                        join (lines[1], before, heard (two, step2, 0.0), rest);
                    }
                }
                else
                {
                    const auto old = heard (two, step2, 0.0);
                    two.pass();
                    join (lines[1], old, heard (two, step2, 0.0), rest);
                }
            }

            one.at += rest * step1;
            two.at += rest * step2;
            straight[Edge::reach] += one.value (shape);
            lines[0][Edge::reach] += sound (one, noise);
            lines[1][Edge::reach] += sound (two, 0.0);

            place = (place + 1) % (int) past.size();
            past[(size_t) place] = shift (straight);
            const double a = shift (lines[0]), b = shift (lines[1]);
            return now[0] * a + now[1] * b;
        }

    private:
        using Line = std::array<double, 2 * Edge::reach>;

        // The place in a turn, and the waves that read it
        struct Turn
        {
            double at = 0.0, low = 0.0, share = 0.0;   // share: 1 / number of waves
            bool sine = false, triangle = false, saw = false, pulse = false;
            bool down = true, rising = true;           // the pulse, the triangle

            void set (bool si, bool tr, bool sa, bool pu, bool noise, double width)
            {
                sine = si;
                triangle = tr;
                saw = sa;
                pulse = pu;
                const int count = si + tr + sa + pu + noise;
                share = count > 0 ? 1.0 / count : 0.0;
                low = Tuning::narrowest + std::clamp (width, 0.0, 1.0);
            }

            void start (double newAt)
            {
                at = newAt;
                down = at < low;
                rising = at < 0.5;
            }

            double edge() const { return std::max (at, std::min ({ 1.0, down ? low : 1.0, rising ? 0.5 : 1.0 })); }
            double wait (double step) const { return step > 0.0 ? (edge() - at) / step : 2.0; }

            // True when a new turn begins
            bool pass()
            {
                at = edge();

                if (down && at >= low)
                    down = false;
                else if (rising && at >= 0.5)
                    rising = false;
                else
                {
                    at = 0.0;
                    down = rising = true;
                    return true;
                }

                return false;
            }

            static double falling (Shape shape) { return shape == Shape::chipped ? 4.0 - 2.0 * Tuning::chip : 4.0; }

            double value (Shape shape) const
            {
                double y = 0.0;

                if (sine)     y -= std::sin (twoPi * at);
                if (saw)      y += 2.0 * at - 1.0;
                if (pulse)    y += down ? -1.0 : 1.0;
                if (triangle) y += rising ? 4.0 * at - 1.0 : falling (shape) * (1.0 - at) - 1.0;

                return share * y;
            }

            double slope (Shape shape, double step) const
            {
                double y = 0.0;

                if (sine)     y -= twoPi * std::cos (twoPi * at);
                if (saw)      y += 2.0;
                if (triangle) y += rising ? 4.0 : -falling (shape);

                return share * step * y;
            }
        };

        static double warm (double x) { return Tuning::height * limit (x * (Tuning::slope + Tuning::cube * x * x)); }

        // What an oscillator gives now, before smoothing
        double sound (const Turn& t, double noise) const
        {
            const double y = t.value (shape) + noise;
            return shape == Shape::warm ? warm (y) : y;
        }

        // The same with its change per sample
        std::array<double, 2> heard (const Turn& t, double step, double noise) const
        {
            double slope = t.slope (shape, step);

            if (shape == Shape::warm)
            {
                const double y = t.value (shape) + noise, bent = warm (y) / Tuning::height;
                slope *= Tuning::height * (1.0 - bent * bent) * (Tuning::slope + 3.0 * Tuning::cube * y * y);
            }

            return { sound (t, noise), slope };
        }

        void join (Line& line, const std::array<double, 2>& before, const std::array<double, 2>& after, double ago) const
        {
            if (before != after)
                edges->add (line, after[0] - before[0], after[1] - before[1], ago);
        }

        static double shift (Line& line)
        {
            const double out = line[0];
            std::move (line.begin() + 1, line.end(), line.begin());
            line.back() = 0.0;
            return out;
        }

        // A new number every second sample and the curve through them between:
        // white up to a quarter of the rate, and no peaks above the numbers
        double hiss()
        {
            between = ! between;

            if (between)
                return noiseScale * (0.6066 * (drawn[2] + drawn[3]) - 0.1345 * (drawn[1] + drawn[4]) + 0.0279 * (drawn[0] + drawn[5]));

            std::move (drawn.begin() + 1, drawn.end(), drawn.begin());
            drawn.back() = draw();
            return noiseScale * drawn[2];
        }

        double draw()   // -1 ... 1
        {
            random ^= random << 13;
            random ^= random >> 17;
            random ^= random << 5;
            return (double) random / 2147483648.0 - 1.0;
        }

        static constexpr double twoPi = 6.28318530717958647692;

        Turn one, two;
        Shape shape = Shape::straight;
        bool noisy = false, sync = false, fresh = true;
        int left = 0, late = 1, place = 0;
        std::array<double, 3> now {}, slide {};   // levels of both, fm in octaves
        double noiseScale = Tuning::noise;
        std::array<Line, 2> lines {};
        Line straight {};                         // the first before the soft limit, for fm
        std::array<double, 256> past {};
        std::array<double, 6> drawn {};
        bool between = false;
        const Edge* edges = &Edge::table();
        uint32_t random = 0x5477696e;
    };
}
