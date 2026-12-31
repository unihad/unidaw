#pragma once

// "Fulcrum", a filter that tips from low pass to high pass, for the voices of
// a modular synth, without engine or JUCE code. It runs at twice the sample
// rate.
//
// One two-pole stage with a low, a band and a high output, 12 dB per octave on
// both sides. Tilt goes from low (0) to high (1) and passes one of two middles:
// the gap, where low and high meet and cancel each other at one frequency, or
// the band. Peak takes damping away; even at its end the stage does not sing
// on its own, it only rings for long.
//
// Two places limit softly: the way that carries the resonance, a little off
// centre, and the input of the first integrator. Both hardly matter below full
// Peak. The stage is solved without a delay in its loop (trapezoidal rule).
//
// Return feeds the output back to the input, through a low cut and a soft
// limit.
//
// The numbers of the sound sit in Tuning.

#include "RungDsp.h"

namespace dawd::fulcrum
{
    enum class Middle { gap, band };

    struct Tuning
    {
        static constexpr double damping = 3.5142;      // of the stage without Peak
        static constexpr double resonance = 3.4887;    // what full Peak takes from it: a little less than there is
        static constexpr double lead = 2.595e-6;       // seconds the damping is ahead
        static constexpr double limit = 0.36195;       // how early the resonance limits
        static constexpr double offset = 0.17605;      // off centre
        static constexpr double leak = 0.60055;        // what passes the limit
        static constexpr double inputLimit = 0.36384;  // of the first integrator
        static constexpr double lowLevel = 1.03178, bandLevel = 0.91384, highLevel = 0.79184;
        static constexpr double follow = 0.784;        // how much of the bent frequency scale the levels follow
        static constexpr double pitch = 1.00586;       // of the cutoff, as a factor
        static constexpr double lowestHz = 5.0, highestHz = 19334.0;
        static constexpr double treblePole = 0.74841;  // of the output, 1 at a quarter of 88.2 kHz
        static constexpr double returnGain = 1.005, returnCutHz = 10.5, returnDrive = 3.21;   // of the output
        static constexpr double returnDelay = 0.6119 / 88200.0;        // seconds until it is back at the input
    };

    class Filter
    {
    public:
        void prepare (double oversampledRate)
        {
            rate = oversampledRate;
            returnCut.set (Tuning::returnCutHz, rate);
            // back at the next sample already: guess ahead, or wait, to get the delay
            ahead = std::max (-1.0, 1.0 - Tuning::returnDelay * rate);
            const double p = Tuning::treblePole * rate / 88200.0;
            b = 1.0 / (1.0 + p);
            a = (1.0 - p) * b;
            reset();
        }

        void reset()
        {
            bandState = lowState = band = last = 0.0;
            returnCut.reset();
            back = lastReturn = x1 = y1 = 0.0;
            fresh = true;
        }

        void setMiddle (Middle m) { middle = m; }

        // Once per block of `steps` calls of process(), which slides there.
        // peak, tilt and feedback: 0 ... 1
        void control (double hz, double peak, double tilt, double feedback, int steps)
        {
            tilt = std::clamp (tilt, 0.0, 1.0);
            const bool viaBand = middle == Middle::band;
            const Slide goal { pi * std::clamp (hz * Tuning::pitch, Tuning::lowestHz, Tuning::highestHz) / rate,
                               Tuning::resonance * std::clamp (peak, 0.0, 1.0),
                               Tuning::returnGain * std::clamp (feedback, 0.0, 1.0),
                               Tuning::lowLevel * (viaBand ? std::max (0.0, 1.0 - 2.0 * tilt) : 1.0 - tilt),
                               Tuning::bandLevel * (viaBand ? 1.0 - std::abs (2.0 * tilt - 1.0) : 0.0),
                               Tuning::highLevel * (viaBand ? std::max (0.0, 2.0 * tilt - 1.0) : tilt) };

            if (fresh || steps < 1)
                now = goal;

            fresh = false;
            const double share = 1.0 / std::max (1, steps);

            for (size_t i = 0; i < now.size(); ++i)
                move[i] = (goal[i] - now[i]) * share;
        }

        // bend: moves the cutoff for this sample, in semitones (FM)
        double process (double x, double bend = 0.0)
        {
            for (size_t i = 0; i < now.size(); ++i)
                now[i] += move[i];

            const auto [angle, resonance, returned, low, mid, high] = now;
            x += returned * back;

            const double w = bend == 0.0 ? angle
                                         : std::clamp (angle * std::exp2 (bend / 12.0), pi * Tuning::lowestHz / rate, pi * Tuning::highestHz / rate);
            const double warp = tangentOver (w), g = w * warp;
            const double scale = 1.0 + Tuning::follow * (warp - 1.0);   // the skirts stay where they belong
            stage (x, g, g / (1.0 + (Tuning::damping - resonance) * 2.0 * rate * Tuning::lead * w), resonance);

            const double y = low * lowOut + scale * (mid * band + scale * high * highOut);
            y1 = b * (y + x1) - a * y1;
            x1 = y;

            if (returned > 0.0)
            {
                const double r = rung::limit (Tuning::returnDrive * returnCut.process (y)) / Tuning::returnDrive;
                back = r + ahead * (r - lastReturn);
                lastReturn = r;
            }

            return y1;
        }

    private:
        static constexpr double pi = filter::pi;
        using Slide = std::array<double, 6>;   // angle, resonance, return, levels of low, band and high

        // tan (x) / x for 0 ... 0.75 within 0.0001 %
        static double tangentOver (double x)
        {
            const double q = x * x;
            return (10395.0 - q * (1260.0 - 21.0 * q)) / (10395.0 - q * (4725.0 - q * (210.0 - q)));
        }

        // g: of the integrators; c: g with the lead of the damping
        void stage (double x, double g, double c, double resonance)
        {
            static const double rest = rung::limit (Tuning::offset);
            static const double steepness = (1.0 - Tuning::leak) / (1.0 - rest * rest);

            // band = bandState + c limited (x - low - damping band + resonance limited (band))
            const double in = x - lowState;
            double v = band + band - last;   // where it was heading
            last = band;

            for (int i = 0; i < 12; ++i)
            {
                double carried = 0.0, steep = 0.0;

                if (resonance > 0.0)
                {
                    const double t = rung::limit (Tuning::limit * v + Tuning::offset);
                    carried = resonance * (steepness * (t - rest) / Tuning::limit + Tuning::leak * v);
                    steep = resonance * (steepness * (1.0 - t * t) + Tuning::leak);
                }

                const double t = rung::limit (Tuning::inputLimit * (in - (Tuning::damping + g) * v + carried));
                const double step = (v - bandState - c * t / Tuning::inputLimit)
                                  / (1.0 + c * (1.0 - t * t) * std::max (0.0, Tuning::damping + g - steep));
                v -= std::clamp (step, -2.0, 2.0);

                if (std::abs (step) < 5.0e-5)   // the next step would be less than its square
                    break;
            }

            band = v;
            highOut = (v - bandState) / g;
            lowOut = lowState + g * v;
            bandState = 2.0 * v - bandState;
            lowState = 2.0 * lowOut - lowState;
        }

        Middle middle = Middle::gap;
        Slide now {}, move {};
        rung::LowCut returnCut;
        double rate = 88200.0, a = 0.0, b = 1.0;
        double bandState = 0.0, lowState = 0.0, band = 0.0, last = 0.0, lowOut = 0.0, highOut = 0.0;
        double back = 0.0, lastReturn = 0.0, ahead = 0.0, x1 = 0.0, y1 = 0.0;
        bool fresh = true;
    };
}
