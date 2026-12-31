#pragma once

// "Trivet", three oscillators and noise for the voices of a modular synth,
// without engine or JUCE code. One Trio per voice; it runs at the oversampled
// rate of the voice.
//
// Every oscillator sweeps through the same waves as Rung: 0 is a rising ramp,
// 1 a triangle, 2 a falling saw, 3 a square, 4 a thin pulse, and everything
// between is a shape of its own. One turn is two straight lines that meet at
// a moving corner, from -1 to 1.
//
// The second and the third can follow the first in two ways:
//   sync   they start their turn again whenever the first one does
//   fm     the wave of the first bends their pitch, up to two octaves up and
//          down. Its level plays no part, so it can stay silent itself. It
//          arrives Tuning::fmLate seconds late, which colours fm with sync
//
// Each jump and sharp bend is found exactly between two samples and
// band-limited over the eight samples around it (Edge). The output is `delay`
// samples late.
//
// The voice passes the pitches as turns per sample. The waves, the levels and
// fm are the places for modulation (knob + depth * source).

#include "BandLimitedEdge.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace dawd::trivet
{
    struct Settings
    {
        struct Osc
        {
            double wave = 2.0;    // 0 ... 4 (above)
            double level = 0.0;   // 0 ... 1
            bool sync = false;    // no meaning for the first
        };

        std::array<Osc, 3> osc { { { 2.0, 1.0, false }, {}, {} } };
        double fm = 0.0;          // 0 ... 1
        double noise = 0.0;       // 0 ... 1
        bool pink = false;
    };

    struct Tuning
    {
        static constexpr double square = 0.50376, thinner = 0.49876;   // high part of a turn at wave 3, and what the way to 4 takes off
        static constexpr double thinnest = 0.0056;                    // but never thinner than this
        static constexpr double fmOctaves = 2.0;
        static constexpr double fmLate = 127.5 / 44100.0;
        static constexpr double lowCutHz = 13.4;
        static constexpr double noise = 2.0;                          // peak at a rate of 44.1 kHz
        // pink: white noise through three low passes, side by side, and a little of it as it is
        static constexpr std::array<double, 3> pinkHz { 13.7, 120.0, 965.0 }, pinkGain { 4.618, 0.907, 0.426 };
        static constexpr double pinkRest = 0.161;
    };

    using Edge = BandLimitedEdge;

    class Trio
    {
    public:
        static constexpr int delay = Edge::reach;

        // Another seed per voice
        void prepare (double rate, uint32_t seed)
        {
            constexpr double twoPi = 6.28318530717958647692;
            *this = {};
            random = seed != 0 ? seed : 1;
            noiseScale = Tuning::noise * std::sqrt (rate / 44100.0);
            keep = std::exp (-twoPi * Tuning::lowCutHz / rate);
            late = std::clamp ((size_t) std::lround (Tuning::fmLate * rate), (size_t) 1, bends.size() - 1);

            for (size_t i = 0; i < pinkKeep.size(); ++i)
                pinkKeep[i] = std::exp (-twoPi * Tuning::pinkHz[i] / rate);
        }

        // In turns. All three run on freely between notes
        void setPhases (double first, double second, double third)
        {
            const std::array<double, 3> at { first, second, third };

            for (size_t i = 0; i < turns.size(); ++i)
            {
                turns[i].at = at[i] - std::floor (at[i]);
                turns[i].before = turns[i].at < turns[i].corner;
            }
        }

        // Waves and levels slide over the next `steps` samples
        void set (const Settings& s, int steps)
        {
            left = std::max (steps, 1);

            for (size_t i = 0; i < turns.size(); ++i)
            {
                auto& t = turns[i];
                const double wave = std::clamp (s.osc[i].wave, 0.0, 4.0), level = std::clamp (s.osc[i].level, 0.0, 1.0);

                if (fresh)
                {
                    t.shape (wave);
                    t.before = t.at < t.corner;
                    t.level = level;
                }

                t.sync = i > 0 && s.osc[i].sync;
                t.waveSlide = (wave - t.wave) / left;
                t.levelSlide = (level - t.level) / left;
            }

            const double loud = std::clamp (s.noise, 0.0, 1.0), goal = loud * loud * noiseScale, fm = std::clamp (s.fm, 0.0, 1.0) * Tuning::fmOctaves;

            if (fresh)
                noiseLevel = goal;

            if (fm > 0.0 && octaves <= 0.0)
                bends.fill (1.0);

            octaves = fm;
            noiseSlide = (goal - noiseLevel) / left;
            pink = s.pink;
            fresh = false;
        }

        // Turns per sample, 0 ... 0.45. They may change with every call
        double next (std::array<double, 3> step)
        {
            if (left > 0)
            {
                --left;
                noiseLevel += noiseSlide;

                for (auto& t : turns)
                {
                    t.level += t.levelSlide;

                    if (t.waveSlide != 0.0)
                        t.shape (t.wave + t.waveSlide);
                }
            }

            if (octaves > 0.0)
            {
                const double bend = bends[(write + bends.size() - late) % bends.size()];
                step[1] = std::min (step[1] * bend, 0.5);
                step[2] = std::min (step[2] * bend, 0.5);
            }

            double rest = 1.0, bend = 0.0;   // of this sample

            // every edge on the way, in order
            for (;;)
            {
                size_t which = 0;
                double wait = 2.0;

                for (size_t i = 0; i < turns.size(); ++i)
                    if (const double w = turns[i].wait (step[i]); w < wait)
                    {
                        wait = w;
                        which = i;
                    }

                const bool edge = wait <= rest;
                const double span = edge ? wait : rest;

                if (octaves > 0.0 && span > 0.0)
                    bend += span * std::exp2 (octaves * (turns[0].value() + 0.5 * span * step[0] * turns[0].slope()));

                for (size_t i = 0; i < turns.size(); ++i)
                    turns[i].at += span * step[i];

                if (! edge)
                    break;

                rest -= span;
                const bool again = ! turns[which].before;
                turn (turns[which], step[which], rest, again);

                if (which == 0 && again)
                    for (size_t i = 1; i < turns.size(); ++i)
                        if (turns[i].sync)
                            turn (turns[i], step[i], rest, true);
            }

            if (octaves > 0.0)
            {
                bends[write] = bend;
                write = (write + 1) % bends.size();
            }

            for (const auto& t : turns)
                line[Edge::reach] += t.level * t.value();

            const double in = line[0] + (noiseLevel > 0.0 ? noiseLevel * hiss() : 0.0);
            std::move (line.begin() + 1, line.end(), line.begin());
            line.back() = 0.0;
            cut = keep * (cut + in - last);
            last = in;
            return cut;
        }

    private:
        struct Turn
        {
            double at = 0.0, wave = -1.0, level = 0.0, waveSlide = 0.0, levelSlide = 0.0;
            double corner = 0.0, rise = 0.0, fall = 0.0;   // slopes per turn before and behind the corner
            bool before = false, sync = false;

            // It starts at -1 and goes on from 1 behind the corner, or meets it there
            void shape (double w)
            {
                wave = w;

                if (w <= 1.0)
                {
                    corner = 1.0 - 0.5 * w;
                    rise = 2.0 / corner;
                    fall = -rise;
                }
                else if (w <= 2.0)
                {
                    corner = 0.5 * (2.0 - w);
                    rise = 2.0 / (1.0 - corner);
                    fall = -rise;
                }
                else
                {
                    corner = w < 3.0 ? 0.5 * (w - 2.0) : 1.0 - std::max (Tuning::square - Tuning::thinner * (w - 3.0), Tuning::thinnest);
                    rise = 0.0;
                    fall = std::min (0.0, 2.0 * (w - 3.0));
                }
            }

            double value() const { return before ? -1.0 + rise * at : 1.0 + fall * (at - corner); }
            double slope() const { return before ? rise : fall; }
            double wait (double step) const { return step > 0.0 ? std::max (0.0, (before ? corner : 1.0) - at) / step : 3.0; }
        };

        // Past the corner, or a new turn
        void turn (Turn& t, double step, double ago, bool again)
        {
            const double value = t.value(), slope = t.slope();
            t.at = again ? 0.0 : std::max (t.at, t.corner);
            t.before = again && t.corner > 0.0;

            if (t.level > 0.0)
                edges->add (line, t.level * (t.value() - value), t.level * step * (t.slope() - slope), ago);
        }

        double hiss()
        {
            random ^= random << 13;
            random ^= random >> 17;
            random ^= random << 5;
            const double white = (double) random / 2147483648.0 - 1.0;

            if (! pink)
                return white;

            double sum = Tuning::pinkRest * white;

            for (size_t i = 0; i < held.size(); ++i)
            {
                held[i] = white + pinkKeep[i] * (held[i] - white);
                sum += Tuning::pinkGain[i] * held[i];
            }

            return sum;
        }

        std::array<Turn, 3> turns;
        int left = 0;
        bool fresh = true, pink = false;
        double octaves = 0.0, noiseLevel = 0.0, noiseSlide = 0.0, noiseScale = Tuning::noise;
        double keep = 1.0, cut = 0.0, last = 0.0;
        std::array<double, 3> pinkKeep {}, held {};
        std::array<double, 1024> bends {};   // how the first bends the others, sample by sample
        size_t late = 1, write = 0;
        std::array<double, 2 * Edge::reach> line {};
        const Edge* edges = &Edge::table();
        uint32_t random = 0x54726976;
    };
}
