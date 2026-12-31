#pragma once

// "Tally", an oscillator of the modular synth, without engine or JUCE code:
// a ramp, a pulse and a square one or two octaves below, all read off one
// counter, plus noise. Because they share the counter, the waves stand in a
// fixed relation to each other and add up to one steady wave. One Oscillator
// per voice; it runs at the oversampled rate of the voice.
//
// The counter runs over four turns of the note in cells of 1/16 turn. The
// ramp rises over one turn; gates cut pieces out of it, which are zero:
//   halves  the second half of each half turn stays
//   width   as halves, but Width moves where it starts
//   teeth   eight pieces per turn
//   pairs   halves and teeth together
// The pulse is high at the end of a turn: for a half, a quarter or as Width
// says. Width 0 is a half turn, 1 a thin needle; ramp and pulse share it.
//
// The low square starts its count half a turn after the ramp, so its edges
// fall between those of the ramp. Four of its shapes are cut by a second
// gate. Its level knob works twice, on the square around its middle and on
// what the gate lets through: the full shape at 1, and lower down the gate
// comes to the front.
//
// Every edge is found exactly between two samples and band-limited over the
// eight around it (Edge). The output is `delay` samples late.
//
// The voice passes the pitch as turns per sample. Settings::width is the
// place for width modulation (knob + depth * source). A voice may add
// widthSpread times a random -1 ... 1 of its own to it.

#include "BandLimitedEdge.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace dawd::tally
{
    enum class Ramp { off, plain, halves, width, teeth, pairs };
    enum class Pulse { off, half, quarter, width };
    // octave below: square, high for a quarter, two and four bursts; two octaves below: square, a quarter
    enum class Low { square, quarter, twoBursts, fourBursts, deepSquare, deepQuarter };

    struct Settings
    {
        Ramp ramp = Ramp::plain;
        Pulse pulse = Pulse::off;
        Low low = Low::square;
        double width = 0.5;       // 0 ... 1
        double lowLevel = 0.0;    // 0 ... 1
        double noise = 0.0;       // 0 ... 1
    };

    struct Tuning
    {
        static constexpr double widest = 0.4975, thinnest = 0.01;   // high part of a turn
        static constexpr double noise = 2.0;                        // peak at a rate of 44.1 kHz
        static constexpr double widthSpread = 0.04;
        // cents above the tempered pitch at C4 and more per octave
        static constexpr double stretch = 8.1, stretchPerOctave = 0.98;
    };

    // For a voice that wants the slightly wide tuning
    inline double stretchCents (double note) { return Tuning::stretch + Tuning::stretchPerOctave * (note - 60.0) / 12.0; }

    using Edge = BandLimitedEdge;

    class Oscillator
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

        // turns: 0 ... 4, where the counter stands. It runs on between notes
        void setPhase (double turns)
        {
            at = 16.0 * (turns - 4.0 * std::floor (turns / 4.0));
            at = at < cells ? at : 0.0;
            settle();
        }

        // Levels slide over the next `steps` samples; shapes and width hold until the next call
        void set (const Settings& s, int steps)
        {
            const bool changed = fresh || s.ramp != ramp || s.pulse != pulse || s.low != low;
            ramp = s.ramp;
            pulse = s.pulse;
            low = s.low;
            const double high = std::max (Tuning::thinnest, Tuning::widest - 0.5 * std::clamp (s.width, 0.0, 1.0));
            opens = 16.0 * high;
            const double v = std::clamp (s.lowLevel, 0.0, 1.0), n = std::clamp (s.noise, 0.0, 1.0);
            const double goalMiddle = middleOf (high, v), goalNoise = noiseScale * n * n;

            if (fresh)
            {
                lowLevel = v;
                noise = goalNoise;
                middle = goalMiddle;
            }

            if (changed)
                settle();

            fresh = false;
            left = std::max (steps, 1);
            slideLow = (v - lowLevel) / left;
            slideNoise = (goalNoise - noise) / left;
            slideMiddle = (goalMiddle - middle) / left;
        }

        // step: turns per sample, 0 ... 0.45. It may change with every call (FM)
        double next (double step)
        {
            if (left > 0)
            {
                --left;
                lowLevel += slideLow;
                noise += slideNoise;
                middle += slideMiddle;
            }

            const double move = 16.0 * step, end = at + move;

            // every edge on the way, in order
            for (;;)
            {
                const double border = cell + 1;
                const bool cut = ! open && opening() < border;
                const double edge = cut ? std::max (at, opening()) : border;

                if (edge > end)
                    break;

                const double old = wave (edge);
                const bool rising = ramping();

                if (cut)
                    open = true;
                else
                    enter (cell + 1);

                const double jump = wave (edge) - old, bend = (ramping() - rising) * move / 8.0;

                if (jump != 0.0 || bend != 0.0)
                    edges->add (line, jump, bend, move > 0.0 ? (end - edge) / move : 0.0);

                at = edge;
            }

            at = end;
            line[Edge::reach] += wave (at) - middle;

            if (at >= cells)
            {
                at -= cells;
                cell -= cells;
                origin -= cells;
            }

            const double out = line[0];
            std::move (line.begin() + 1, line.end(), line.begin());
            line.back() = 0.0;
            return noise > 0.0 ? out + noise * draw() : out;
        }

    private:
        static constexpr int cells = 64;   // four turns

        // Where the width gate of this half turn opens
        double opening() const { return 8.0 * (cell / 8) + 8.0 - opens; }

        void enter (int newCell)
        {
            cell = newCell;

            if (cell % 8 == 0)
                open = false;

            const int n = cell % 16, c = (cell + cells - 8) % cells;   // of the ramp, of the low square
            origin = cell - n;
            gate = ramp == Ramp::plain || (ramp == Ramp::halves && (n & 4)) || (ramp == Ramp::teeth && (n & 1))
                   || (ramp == Ramp::pairs && (n & 4) && (n & 1));
            pulseHigh = (pulse == Pulse::half && n >= 8) || (pulse == Pulse::quarter && n >= 12);
            const bool deep = low == Low::deepSquare || low == Low::deepQuarter;
            lowHigh = (c & (deep ? 32 : 16)) ? 0.5 : -0.5;
            lowGate = low == Low::quarter ? (c & 8) != 0 : low == Low::twoBursts ? (c & 4) != 0 : low == Low::fourBursts ? (c & 2) != 0
                    : low == Low::deepQuarter ? (c & 16) != 0 : true;
        }

        void settle()   // everything from the place of the counter
        {
            enter ((int) at);
            open = at >= opening();
        }

        bool ramping() const { return gate || (ramp == Ramp::width && open); }

        // Without smoothing; every part is 2 high, as a full wave from -1 to 1
        double wave (double place) const
        {
            double y = ramping() ? (place - origin) / 8.0 : 0.0;

            if (pulseHigh || (pulse == Pulse::width && open && cell % 16 >= 8))
                y += 2.0;

            return lowGate ? y + 2.0 * lowLevel * (0.5 + lowLevel * lowHigh) : y;
        }

        // Mean of the wave, so that the output has none
        double middleOf (double high, double v) const
        {
            double m = 0.0;

            switch (ramp)
            {
                case Ramp::off:    break;
                case Ramp::plain:  m = 1.0; break;
                case Ramp::halves: m = 0.625; break;
                case Ramp::width:  m = 2.0 * high * (1.5 - high); break;
                case Ramp::teeth:  m = 0.53125; break;
                case Ramp::pairs:  m = 0.328125; break;
            }

            m += pulse == Pulse::half ? 1.0 : pulse == Pulse::quarter ? 0.5 : pulse == Pulse::width ? 2.0 * high : 0.0;
            return m + (low == Low::square || low == Low::deepSquare ? v : 0.5 * v);
        }

        double draw()   // -1 ... 1
        {
            random ^= random << 13;
            random ^= random >> 17;
            random ^= random << 5;
            return (double) random / 2147483648.0 - 1.0;
        }

        Ramp ramp = Ramp::plain;
        Pulse pulse = Pulse::off;
        Low low = Low::square;
        double at = 0.0, origin = 0.0, opens = 4.0, lowHigh = -0.5;
        int cell = 0, left = 0;
        bool open = false, gate = true, pulseHigh = false, lowGate = true, fresh = true;
        double lowLevel = 0.0, noise = 0.0, middle = 0.0, slideLow = 0.0, slideNoise = 0.0, slideMiddle = 0.0;
        double noiseScale = Tuning::noise;
        std::array<double, 2 * Edge::reach> line {};
        const Edge* edges = &Edge::table();
        uint32_t random = 0x54616c6c;
    };
}
