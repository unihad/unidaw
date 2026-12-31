#pragma once

// "Trestle", a ladder low pass with 24 or 12 dB per octave, without engine or
// JUCE code: a module for the voices of a modular synth. It runs at twice the
// sample rate.
//
// Four equal one-pole stages in a loop, solved without a delay in the way
// back (trapezoidal rule). Every stage limits what comes in (tanh), the first
// one together with the way back and a little off centre, so a loud input
// gets warmer stage by stage. 12 dB listens after the second stage; the loop
// is the same. The way back cuts the lowest lows and the stages make up for
// it, so the self-oscillation (from about Peak 85 % on) sits on the cutoff;
// below some 90 Hz the cut takes too much and it does not sing.
// A soft limit follows, and high cutoffs lose a little of the very top.
//
// Return feeds the output back to the input, through a low cut and a limit:
// first more body, then growl, at the end of the knob a howl of its own.
//
// The numbers of the sound sit in Tuning.

#include "RungDsp.h"

namespace dawd::trestle
{
    enum class Slope { db24, db12 };

    struct Tuning
    {
        static constexpr double drive = 0.2746;         // full oscillator level at the first stage
        static constexpr double inputOffset = -0.3666;  // asymmetry of the first limit
        static constexpr double feedback = 5.5703;      // loop gain at full Peak
        static constexpr double stageDrive = 1.2451;    // how early the later stages limit
        static constexpr double loopCutHz = 16.86;
        static constexpr double outputDrive = 2.6358, outputOffset = -0.1281, outputGain = 1.1089;
        static constexpr double topLoss = 0.2915, topLossHz = 11840.0, mostTopLoss = 0.3;
        static constexpr double returnGain = 8.498, returnCutHz = 23.07, returnDrive = 4.312;
        static constexpr double lowCutHz = 20.7, outputLowCutHz = 3.0;
        static constexpr double lowestHz = 5.0, highestHz = 19900.0;
        static constexpr double noise = 1.0e-5;         // something to start singing from
    };

    class Filter
    {
    public:
        void prepare (double oversampledRate, uint32_t seed = 0x54726573)
        {
            rate = oversampledRate;
            random.s = seed;
            inputCut.set (Tuning::lowCutHz, rate);
            outputCut.set (Tuning::outputLowCutHz, rate);
            returnCut.set (Tuning::returnCutHz, rate);
            loopG = std::tan (pi * Tuning::loopCutHz / rate);
            reset();
        }

        void reset()
        {
            stage = {};
            held = {};
            loopHeld = older = back = before = beforeThat = 0.0;
            inputCut.reset();
            outputCut.reset();
            returnCut.reset();
            fresh = true;
        }

        void setSlope (Slope s) { slope = s; }

        // Once per block of `steps` calls of process(), which slides there.
        // peak and feedback: 0 ... 1
        void control (double hz, double peak, double feedback, int steps)
        {
            hz = std::clamp (hz, Tuning::lowestHz, Tuning::highestHz);
            const double top = hz / Tuning::topLossHz;

            // the low cut in the loop turns the phase: an eighth of a turn per stage at hz with it
            const double turn = std::tan (0.25 * std::atan (Tuning::loopCutHz / hz));

            Coefs goal;
            goal.w = pi * hz * (1.0 - turn) / (1.0 + turn) / rate;
            goal.loop = Tuning::feedback * std::clamp (peak, 0.0, 1.0);
            goal.topLoss = std::min (Tuning::topLoss * top * top, Tuning::mostTopLoss);
            goal.back = Tuning::returnGain * std::clamp (feedback, 0.0, 1.0);

            if (fresh || steps < 1)
                now = goal;

            fresh = false;
            const double share = 1.0 / std::max (1, steps);
            move = { (goal.w - now.w) * share, (goal.loop - now.loop) * share, (goal.topLoss - now.topLoss) * share, (goal.back - now.back) * share };
        }

        // x: at the level of Rung's oscillator; bend: moves the cutoff for
        // this sample, in semitones (filter FM)
        double process (double x, double bend = 0.0)
        {
            static const double outputRest = rung::limit (Tuning::outputOffset);
            now.w += move.w;
            now.loop += move.loop;
            now.topLoss += move.topLoss;
            now.back += move.back;

            const double w = bend == 0.0 ? now.w : std::min (now.w * std::exp2 (bend / 12.0), pi * Tuning::highestHz / rate);
            const double in = Tuning::drive * inputCut.process (x + now.back * back) + Tuning::noise * random.next();
            solve (in, tangent (w));

            const double y = outputCut.process (slope == Slope::db24 ? stage[3] : stage[1]);
            const double out = (rung::limit (Tuning::outputDrive * y + Tuning::outputOffset) - outputRest) * (Tuning::outputGain / Tuning::outputDrive);

            // the return listens in front of the last limit and has its own
            if (now.back > 0.0)
                back = rung::limit (Tuning::returnDrive * returnCut.process (y * Tuning::outputGain * (1.0 - outputRest * outputRest))) / Tuning::returnDrive;

            const double smooth = before + now.topLoss * (out - 2.0 * before + beforeThat);
            beforeThat = before;
            before = out;
            return smooth;
        }

    private:
        static constexpr double pi = filter::pi;

        struct Coefs { double w = 0.0, loop = 0.0, topLoss = 0.0, back = 0.0; };

        // tan for 0 ... 0.75 (19.9 kHz at 88.2 kHz) within 0.0001 %
        static double tangent (double x)
        {
            const double q = x * x;
            return x * (10395.0 - q * (1260.0 - 21.0 * q)) / (10395.0 - q * (4725.0 - q * (210.0 - q)));
        }

        // One step of the four stages: y[i] = g (limited (y[i - 1]) - y[i]) + held[i],
        // with the way back from the last one into the first limit. For a guess of
        // the last stage all others follow in turn, so one unknown: Newton from
        // where it was heading.
        void solve (double in, double g)
        {
            static const double rest = rung::limit (Tuning::inputOffset);
            constexpr double d = Tuning::stageDrive;
            const double h = 1.0 / (1.0 + g), G = h * g, loop = now.loop / (1.0 + loopG);
            const double old = stage[3];
            double guess = 2.0 * old - older;
            std::array<double, 4> steep;   // of each stage over the guess

            for (int n = 0; n < 12; ++n)
            {
                double t = rung::limit (in - loop * (guess - loopHeld) + Tuning::inputOffset);
                stage[0] = G * (t - rest) + h * held[0];
                steep[0] = -G * (1.0 - t * t) * loop;

                for (size_t i = 1; i < 4; ++i)
                {
                    t = rung::limit (d * stage[i - 1]);
                    stage[i] = G / d * t + h * held[i];
                    steep[i] = G * (1.0 - t * t) * steep[i - 1];
                }

                const double step = (stage[3] - guess) / (1.0 - steep[3]);
                guess += step;

                if (now.loop == 0.0 || std::abs (step) < 1.0e-3)   // what is left is its square
                {
                    for (size_t i = 0; i < 4; ++i)
                        stage[i] += steep[i] * step;

                    break;
                }
            }

            older = old;

            for (size_t i = 0; i < 4; ++i)
                held[i] = 2.0 * stage[i] - held[i];

            loopHeld += 2.0 * loopG / (1.0 + loopG) * (stage[3] - loopHeld);
        }

        Slope slope = Slope::db24;
        Coefs now, move;
        std::array<double, 4> stage {}, held {};
        rung::LowCut inputCut, outputCut, returnCut;
        rung::Random random;
        double rate = 88200.0, loopG = 0.0, loopHeld = 0.0, older = 0.0, back = 0.0, before = 0.0, beforeThat = 0.0;
        bool fresh = true;
    };
}
