#pragma once

// "Skim": a resonant two-pole high pass for the modular synth, without engine
// or JUCE code. One voice, one channel, at twice the sample rate.
//
// Two one-pole stages in a loop. The first takes what comes back, the second
// holds the output: the input reaches it as through a capacitor, so jumps pass
// at once and slow movement drains away. What comes back is the output times
// the resonance, limited behind that gain; it holds the self-oscillation at a
// steady level. The way out has a second soft limit.
//
// Two characters:
//   rough  both limits are lopsided (even harmonics), and lows do not vanish:
//          about a third of them stays, upside down. Sings from Peak 0.87 on.
//   lean   both limits are even (odd harmonics only), lows fall by 6 dB per
//          octave, 12 close to the cutoff. Sings from Peak 0.56 on.
//
// The limits work on the level: a full oscillator is 1 high, as in RungDsp.h.
// Solved without a delay in the loop (trapezoidal rule). The numbers of the
// sound sit in Tuning.

#include "RungDsp.h"

namespace dawd::skim
{
    enum class Character { rough, lean };

    struct Tuning
    {
        double first, second;           // corners of the stages, times the cutoff
        double lows;                    // share of the input in the second stage
        double feedback, bend;          // loop gain at Peak p: feedback * p + bend * p^2
        double backHigh, backLow;       // limits of what comes back, above and below 0
        double outHigh, outLow;         // limits of the output
        double gain;
        double top;                     // share of the sample rate where the cutoff bends down
    };

    inline const Tuning& tuningOf (Character c)
    {
        static constexpr Tuning rough { 0.3715, 2.0903, -0.3456, 1.2864, 0.0959, 1.355, 2.894, 1.152, 1.909, 1.0902, 1.0 };
        static constexpr Tuning lean { 1.2958, 0.6338, 0.0, 5.5933, -0.1482, 1.9203, 1.9203, 1.918, 1.918, 1.1848, 0.62 };
        return c == Character::lean ? lean : rough;
    }

    class HighPass
    {
    public:
        void prepare (double oversampledRate, uint32_t seed = 0x536b696d)
        {
            rate = oversampledRate;
            random.s = seed;
            reset();
        }

        void reset()
        {
            state1 = state2 = last = older = 0.0;
            fresh = true;
        }

        // peak: 0 ... 1. Slides to the new setting within `steps` calls of process()
        void set (Character character, double hz, double peak, int steps)
        {
            tuning = &tuningOf (character);
            peak = std::clamp (peak, 0.0, 1.0);
            // exact at the resonance, a little below the cutoff; a strong one
            // would still go sharp near the top of the band
            const double own = std::sqrt (tuning->first * tuning->second), share = hz / (rate * tuning->top);
            hz /= 1.0 + share * share;
            goalG = std::tan (rung::pi * std::clamp (own * hz / rate, 1.0e-5, 0.49)) / own;
            goalK = peak * (tuning->feedback + tuning->bend * peak);

            if (fresh || steps < 1)
            {
                g = goalG;
                k = goalK;
            }

            fresh = false;
            left = g == goalG && k == goalK ? 0 : std::max (0, steps);
            h1 = 1.0 / (1.0 + g * tuning->first);
            h2 = 1.0 / (1.0 + g * tuning->second);
        }

        double process (double x)
        {
            if (left > 0)
            {
                const double f = 1.0 / left--;
                g += (goalG - g) * f;
                k += (goalK - k) * f;
                h1 = 1.0 / (1.0 + g * tuning->first);
                h2 = 1.0 / (1.0 + g * tuning->second);
            }

            const auto& t = *tuning;
            // a breath of noise, as the loop needs something to start singing from
            x += 1.0e-5 * random.next();

            // The output u = a + b * back (k u). b * k stays below 1 at any
            // cutoff, so there is one solution, and it lies within b * limit of a.
            const double g1 = g * t.first, g2 = g * t.second;
            const double a = h2 * (state2 + x + g2 * (h1 * state1 + t.lows * x)), b = h2 * g2 * h1;
            const double low = a - b * t.backLow, high = a + b * t.backHigh;
            double u = k == 0.0 ? a : std::clamp (2.0 * last - older, low, high), back = 0.0;   // goes on as before

            for (int i = 0; k != 0.0 && i < 12; ++i)
            {
                const double top = k * u > 0.0 ? t.backHigh : t.backLow, v = rung::limit (k * u / top);
                back = top * v;
                const double slope = k * (1.0 - v * v);
                const double next = std::clamp (u - (u - a - b * back) / (1.0 - b * slope), low, high), move = std::abs (next - u);
                back += slope * (next - u);
                u = next;

                if (move < 1.0e-4)   // the next step would be about the square of it
                    break;
            }

            older = last;
            last = u;
            const double first = h1 * (state1 + back);
            state1 -= 2.0 * g1 * first;
            state2 += 2.0 * g2 * (first + t.lows * x - u);

            const double top = u > 0.0 ? t.outHigh : t.outLow;
            return t.gain * top * rung::limit (u / top);
        }

    private:
        const Tuning* tuning = &tuningOf (Character::rough);
        rung::Random random;
        double rate = 88200.0, g = 0.0, k = 0.0, goalG = 0.0, goalK = 0.0, h1 = 1.0, h2 = 1.0;
        double state1 = 0.0, state2 = 0.0, last = 0.0, older = 0.0;
        int left = 0;
        bool fresh = true;
    };
}
