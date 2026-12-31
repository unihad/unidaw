#pragma once

// "Yoke", a pair of simple oscillators of the modular synth, without engine
// or JUCE code. One Pair per voice; it runs at the oversampled rate of the
// voice.
//
//   first   triangle (its top is rounded, its foot sharp), falling saw, a
//           pulse whose low part Width narrows until nothing is left, or noise
//   second  falling saw, square, a thin pulse, or cross
//
// Cross multiplies the first oscillator with the square of the second, also
// when the first one is turned down. Both inputs are off centre: the square
// shuts the product off for half of its turn. With the first oscillator turned
// up as well the gap fills, and the product of the two is what remains, plus
// some of the square.
//
// Every wave runs from -1 to 1 before Tuning::level. Each jump and sharp bend
// is found exactly between two samples, in the finished mix, and band-limited
// over the eight samples around it (Edge); so cross is as clean as the rest.
// The output is `delay` samples late.
//
// The voice passes both pitches as turns per sample. Settings::width and the
// levels are the places for modulation (knob + depth * source).

#include "BandLimitedEdge.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace dawd::yoke
{
    enum class First { triangle, saw, pulse, noise };
    enum class Second { saw, square, thin, cross };

    struct Settings
    {
        First first = First::saw;
        Second second = Second::saw;
        double width = 0.0;                 // 0 (about a square) ... 1 (silent)
        double level1 = 1.0, level2 = 0.0;  // 0 ... 1
    };

    struct Tuning
    {
        static constexpr double level = 2.0;        // twice as loud as the oscillator of Rung
        static constexpr double widest = 0.505;     // low part of a turn at width 0
        static constexpr double square = 0.498, thin = 0.095;
        static constexpr double round = 0.1465;     // of a turn, around the top of the triangle
        static constexpr double offset1 = 0.5, offset2 = 1.0;   // cross = (first - offset1) * (square - offset2)
        static constexpr double noise = 2.0;        // peak at a rate of 44.1 kHz
    };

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
            noiseScale = Tuning::noise * std::sqrt (rate / 44100.0);
        }

        // In turns. Both run on freely between notes
        void setPhases (double first, double second)
        {
            one.at = first - std::floor (first);
            two.at = second - std::floor (second);
            settle();
        }

        // Levels slide over the next `steps` samples; waves and width hold until the next call
        void set (const Settings& s, int steps)
        {
            const bool changed = fresh || s.first != first || s.second != second;
            first = s.first;
            second = s.second;
            one.low = first == First::pulse ? Tuning::widest * (1.0 - std::clamp (s.width, 0.0, 1.0)) : 0.0;
            two.low = second == Second::saw ? 0.0 : second == Second::thin ? Tuning::thin : Tuning::square;

            if (changed)
                settle();

            const double goal1 = Tuning::level * std::clamp (s.level1, 0.0, 1.0), goal2 = Tuning::level * std::clamp (s.level2, 0.0, 1.0);
            const double goalMiddle = middleOf (goal1, goal2);

            if (fresh)
            {
                level1 = goal1;
                level2 = goal2;
                middle = goalMiddle;
            }

            fresh = false;
            left = std::max (steps, 1);
            slide1 = (goal1 - level1) / left;
            slide2 = (goal2 - level2) / left;
            slideMiddle = (goalMiddle - middle) / left;
        }

        // Turns per sample, 0 ... 0.45. They may change with every call (FM)
        double next (double step1, double step2)
        {
            if (left > 0)
            {
                --left;
                level1 += slide1;
                level2 += slide2;
                middle += slideMiddle;
            }

            double rest = 1.0;   // of this sample

            // every edge on the way, in order
            for (;;)
            {
                const double wait1 = one.wait (step1), wait2 = two.wait (step2), wait = std::min (wait1, wait2);

                if (wait > rest)
                    break;

                one.at += wait * step1;
                two.at += wait * step2;
                rest -= wait;
                auto& turn = wait1 <= wait2 ? one : two;
                turn.at = turn.edge();
                const double old = wave (0.0), oldSlope = slope (step1, step2);
                turn.pass();
                const double jump = wave (0.0) - old, bend = slope (step1, step2) - oldSlope;

                if (jump != 0.0 || bend != 0.0)
                    edges->add (line, jump, bend, rest);
            }

            one.at += rest * step1;
            two.at += rest * step2;
            line[Edge::reach] += wave (first == First::noise ? noiseScale * draw() : 0.0) - middle;

            const double out = line[0];
            std::move (line.begin() + 1, line.end(), line.begin());
            line.back() = 0.0;
            return out;
        }

    private:
        // The place in a turn. A pulse starts the turn with its low part
        struct Turn
        {
            double at = 0.0, low = 0.0;
            bool down = false;

            double edge() const { return down ? std::max (at, low) : 1.0; }
            double wait (double step) const { return step > 0.0 ? std::max (0.0, edge() - at) / step : 2.0; }

            void pass()
            {
                if (down)
                {
                    down = false;
                    return;
                }

                at = 0.0;
                down = low > 0.0;
            }
        };

        void settle()
        {
            one.down = one.at < one.low;
            two.down = two.at < two.low;
        }

        static double saw (double at) { return 1.0 - 2.0 * at; }

        static double triangle (double at)
        {
            const double top = std::abs (at - 0.5), in = std::max (0.0, 0.5 * Tuning::round - top);
            return 1.0 - 4.0 * top - 4.0 / Tuning::round * in * in;
        }

        double firstWave (double noise) const
        {
            switch (first)
            {
                case First::triangle: return triangle (one.at);
                case First::saw:      return saw (one.at);
                case First::pulse:    return one.down ? -1.0 : 1.0;
                case First::noise:    break;
            }

            return noise;
        }

        // Without smoothing
        double wave (double noise) const
        {
            const double a = firstWave (noise), b = second == Second::saw ? saw (two.at) : two.down ? -1.0 : 1.0;
            return level1 * a + level2 * (second == Second::cross ? (a - Tuning::offset1) * (b - Tuning::offset2) : b);
        }

        // Its change per sample
        double slope (double step1, double step2) const
        {
            double a = 0.0;

            if (first == First::saw)
                a = -2.0 * step1;
            else if (first == First::triangle)
                a = step1 * std::clamp ((0.5 - one.at) * 8.0 / Tuning::round, -4.0, 4.0);

            const double b = second == Second::saw ? -2.0 * step2 : second == Second::cross ? a * ((two.down ? -1.0 : 1.0) - Tuning::offset2) : 0.0;
            return level1 * a + level2 * b;
        }

        // Mean of the wave, taken out of the output. For cross that of two
        // pitches that do not lock
        double middleOf (double l1, double l2) const
        {
            const double a = first == First::triangle ? -Tuning::round * Tuning::round / 3.0 : first == First::pulse ? 1.0 - 2.0 * one.low : 0.0;
            const double b = second == Second::saw ? 0.0 : 1.0 - 2.0 * two.low;
            return l1 * a + l2 * (second == Second::cross ? (a - Tuning::offset1) * (b - Tuning::offset2) : b);
        }

        double draw()   // -1 ... 1
        {
            random ^= random << 13;
            random ^= random >> 17;
            random ^= random << 5;
            return (double) random / 2147483648.0 - 1.0;
        }

        First first = First::saw;
        Second second = Second::saw;
        Turn one, two;
        int left = 0;
        bool fresh = true;
        double level1 = 0.0, level2 = 0.0, middle = 0.0, slide1 = 0.0, slide2 = 0.0, slideMiddle = 0.0;
        double noiseScale = Tuning::noise;
        std::array<double, 2 * Edge::reach> line {};
        const Edge* edges = &Edge::table();
        uint32_t random = 0x596f6b65;
    };
}
