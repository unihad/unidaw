#pragma once

// "Terrace": low pass for the voices of a modular synth, 24 or 12 dB per
// octave, without engine or JUCE code. Runs at the oversampled rate.
//
// Four equal one-pole stages in a loop, solved without a delay in the way
// back (trapezoidal rule). 24 dB listens after the last stage, 12 dB after the
// second one; the loop is the same. Only the way back limits (tanh), so
// without Peak the filter is linear at every level. The input rises with Peak,
// which gives back half of the level the loop takes away.
//
// Tone: lively sings on the cutoff from Peak 95 % on, at a steady level; calm
// has a weaker loop that rings long but never sings on its own.
//
// The numbers of the sound sit in Tuning.

#include "RungDsp.h"

namespace dawd::terrace
{
    constexpr double pi = filter::pi;

    enum class Slope { db24, db12 };
    enum class Tone { lively, calm };

    struct Tuning
    {
        double feedback;    // loop gain at full Peak (4 starts to sing)
        double limit;       // how early the way back limits: tanh (limit x) / limit
        double pitch;       // of the cutoff, as a factor
        static constexpr double makeUp = 0.6496;    // more input at full Peak
        static constexpr double topHz = 20710.0;    // the cutoff bends towards this
        static constexpr double topBend = 6.4425;
        static constexpr double floorHz = 5.0;

        static constexpr Tuning of (Tone t)
        {
            return t == Tone::lively ? Tuning { 4.2198, 2.8513, 1.0 } : Tuning { 3.7471, 2.2375, 1.0118 };
        }
    };

    class LowPass
    {
    public:
        // What the filter runs with. The caller may slide between two of them.
        struct Coefs
        {
            double g = 0.1, feedback = 0.0, gain = 1.0;

            void slide (const Coefs& to, double f)
            {
                g += (to.g - g) * f;
                feedback += (to.feedback - feedback) * f;
                gain += (to.gain - gain) * f;
            }
        };

        // peak: 0 ... 1
        static Coefs coefs (Tone tone, double hz, double peak, double rate)
        {
            peak = std::clamp (peak, 0.0, 1.0);
            return { stage (tone, hz, rate), Tuning::of (tone).feedback * peak, 1.0 + Tuning::makeUp * peak };
        }

        // g of the stages at a cutoff. Filter FM: once per sample with
        // hz * bend (depth, wave).
        static double stage (Tone tone, double hz, double rate)
        {
            hz = std::max (hz, Tuning::floorHz) * Tuning::of (tone).pitch;

            if (hz > 0.3 * Tuning::topHz)   // below it is a thousandth of a semitone
                hz /= std::pow (1.0 + std::pow (hz / Tuning::topHz, Tuning::topBend), 1.0 / Tuning::topBend);

            return std::tan (pi * std::min (hz / rate, 0.49));
        }

        // Filter FM: the cutoff follows an oscillator (wave -1 ... 1) in pitch;
        // semitones is the way from its lowest to its highest point
        static double bend (double semitones, double wave) { return std::exp2 (semitones * wave / 24.0); }

        void reset() { state = {}; last = 0.0; }

        double process (double x, const Coefs& c, Slope slope, Tone tone)
        {
            const double limitAt = Tuning::of (tone).limit;
            const double h = 1.0 / (1.0 + c.g), G = c.g * h;
            // last stage = a * node + b, with what the stages hold
            const double b = h * (state[3] + G * (state[2] + G * (state[1] + G * state[0])));
            const double a = G * G * G * G, in = x * c.gain;
            double back = 0.0;

            if (c.feedback > 0.0)
            {
                // y = a (in - feedback * limit (y)) + b, Newton from the last value
                const double ka = c.feedback * a, goal = a * in + b;
                double y = last;

                for (int i = 0; i < 6; ++i)
                {
                    const double t = rung::limit (limitAt * y), slopeAt = 1.0 - t * t;
                    const double move = (y + ka * t / limitAt - goal) / (1.0 + ka * slopeAt);
                    y -= move;
                    back = t / limitAt - slopeAt * move;   // at the new y, without another limit()

                    if (std::abs (move) < 1.0e-5)
                        break;
                }

                last = y;
            }

            double v = in - c.feedback * back, half = 0.0;

            for (size_t i = 0; i < state.size(); ++i)
            {
                const double y = G * v + h * state[i];
                state[i] = 2.0 * y - state[i];
                v = y;

                if (i == 1)
                    half = y;
            }

            return slope == Slope::db24 ? v : half;
        }

    private:
        std::array<double, 4> state {};
        double last = 0.0;
    };
}
