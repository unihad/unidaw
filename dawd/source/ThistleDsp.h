#pragma once

// "Thistle", a two-pole resonant low pass, without engine or JUCE code: a
// module of the modular synth. It runs at twice the sample rate.
//
// Two poles make the low pass; the resonance is a loop from the output back
// into the first of them, through a tilt that follows the cutoff. Only the
// signal in this loop limits, so a loud input flattens the peak and leaves
// the rest of the sound alone, and the self-oscillation holds a steady level.
// Everything is solved without a delay in the loop (trapezoidal rule).
//
// Two characters: Burr bends one half of the wave earlier than the other
// (even harmonics) and starts to sing at about 90 % Peak. Sting limits hard
// and evenly, falls off earlier below the cutoff and sings from about 55 %.
//
// Return feeds the output back to the input, through a low cut and a soft
// limit: more body, and with Sting a howl of its own at the end of the knob.
//
// The numbers of the sound sit in Voicing. A curve is a polynomial over the
// cutoff (0 at 1047 Hz, 1 four and a half octaves above), its exponential
// is the value.

#include "RungDsp.h"

namespace dawd::thistle
{
    enum class Character { burr, sting };

    using Curve = std::array<double, 5>;

    struct Voicing
    {
        // low pass: s^2 + width s + square; tilt: (s + zero) / (s + pole); loop gain at full Peak
        Curve square, width, pole, zero, loop;
        std::array<double, 3> tune;      // cents at full Peak, over the cutoff
        double high, low, leak;          // 1 / limit of the loop up and down; what passes them, 0 ... 1
        double outputDrive, outputOffset, gain;
        double outputRest = rung::limit (outputOffset);
    };

    inline const Voicing& voicingOf (Character c)
    {
        static const Voicing burr {
            { 0.69104, 0.29244, 0.01221, 0.08544, 0.0 },
            { 1.20118, 0.16160, 0.18379, 0.24830, 0.0 },
            { -0.51243, -0.03824, -0.32592, -0.02500, 0.0 },
            { 0.06277, 0.20961, -0.38689, -0.07808, 0.0 },
            { 1.16819, 0.01028, 0.17771, 0.30812, 0.0 },
            { -6.655, -0.398, -19.379 }, 1.08265, 0.41239, 0.53245, 0.48502, 0.17731, 0.19486 };
        static const Voicing sting {
            { -1.34697, 0.43660, -0.71054, -0.85543, -0.26548 },
            { 0.16061, 0.45967, -0.21251, -0.78172, -0.57482 },
            { 0.19627, 0.20120, 0.33092, 0.31394, 0.30938 },
            { -1.24227, 1.70542, -1.19373, -0.06213, -1.08471 },
            { 1.14642, -0.32506, -0.32410, 0.54235, 0.58270 },
            { 20.052, 0.788, -84.941 }, 1.95713, 1.95713, 0.09707, 0.0, 0.0, 0.32487 };
        return c == Character::sting ? sting : burr;
    }

    struct Tuning
    {
        static constexpr double lowCutHz = 20.7;
        static constexpr double returnGain = 3.84, returnCutHz = 12.0, returnDrive = 1.28;   // of the output
        static constexpr double highestHz = 19900.0;
        static constexpr double noise = 1.0e-5;   // something to start singing from
    };

    class Filter
    {
    public:
        void prepare (double oversampledRate, uint32_t seed = 0x54686973)
        {
            rate = oversampledRate;
            random.s = seed;
            inputCut.set (Tuning::lowCutHz, rate);
            returnCut.set (Tuning::returnCutHz, rate);
            reset();
        }

        void reset()
        {
            low = slope = tilt = y = last = back = 0.0;
            inputCut.reset();
            returnCut.reset();
            fresh = true;
        }

        void setCharacter (Character c) { character = c; }

        // Once per block of `steps` calls of process(), which slides there.
        // peak and feedback: 0 ... 1
        void control (double hz, double peak, double feedback, int steps)
        {
            const auto& v = voicingOf (character);
            hz = std::clamp (hz, 5.0, Tuning::highestHz);
            peak = std::clamp (peak, 0.0, 1.0);
            const double u = std::clamp ((12.0 * std::log2 (hz / 440.0) - 15.0) / 54.0, -1.0, 49.0 / 54.0);
            const auto at = [u] (const Curve& c) { return std::exp (c[0] + u * (c[1] + u * (c[2] + u * (c[3] + u * c[4])))); };
            const double p2 = peak * peak, cents = (v.tune[0] + u * (v.tune[1] + u * v.tune[2])) * p2 * p2;

            Coefs goal;
            goal.w = pi * std::min (hz * std::exp2 (cents / 1200.0), Tuning::highestHz) / rate;
            goal.square = at (v.square);
            goal.width = at (v.width);
            goal.pole = at (v.pole);
            goal.zero = at (v.zero);
            goal.loop = at (v.loop) * peak;
            goal.back = Tuning::returnGain * std::clamp (feedback, 0.0, 1.0);

            if (fresh || steps < 1)
                now = goal;

            fresh = false;

            for (size_t i = 0; i < goal.all().size(); ++i)
                *move.all()[i] = (*goal.all()[i] - *now.all()[i]) / std::max (1, steps);
        }

        // bend: moves the cutoff for this sample, in semitones (FM)
        double process (double x, double bend = 0.0)
        {
            const auto& v = voicingOf (character);
            now.slide (move);
            x = inputCut.process (x) + now.back * back + Tuning::noise * random.next();

            const double w = bend == 0.0 ? now.w : std::min (now.w * std::exp2 (bend / 12.0), pi * Tuning::highestHz / rate);
            const double g = tangent (w), A = now.square, D = now.zero - now.pole;
            const double tiltScale = 1.0 / (1.0 + g * now.pole), scale = 1.0 / (1.0 + g * (now.width + g * A));

            // output = base + share * limited (output)
            const double tilt0 = tiltScale * tilt, tilt1 = tiltScale * g, gk = scale * g * now.loop;
            const double base = scale * (low + g * (slope + g * A * x)) + gk * D * tilt0;
            const double share = gk * (1.0 + D * tilt1);
            double u = 0.0, d = 1.0, step = 0.0;
            const double before = y;
            y += y - last;   // where it was heading
            last = before;

            for (int i = 0; i < 12; ++i)
            {
                limit (v, y, u, d);
                step = (y - base - share * u) / std::max (1.0 - share * d, 0.05);
                y -= step;

                if (std::abs (step) < 1.0e-4)   // the next step would be its square
                    break;
            }

            u -= d * step;
            y = base + share * u;
            tilt = 2.0 * (tilt0 + tilt1 * u) - tilt;
            low = 2.0 * y - low;
            slope += 2.0 * g * A * (x - y);

            double out = y;

            if (v.outputDrive > 0.0)
                out = (rung::limit (v.outputDrive * y + v.outputOffset) - v.outputRest) / v.outputDrive;

            out *= v.gain;
            back = now.back > 0.0 ? rung::limit (Tuning::returnDrive * returnCut.process (out)) / Tuning::returnDrive : 0.0;
            return out;
        }

    private:
        static constexpr double pi = filter::pi;

        struct Coefs
        {
            double w = 0.0, square = 1.0, width = 2.0, pole = 1.0, zero = 1.0, loop = 0.0, back = 0.0;

            std::array<double*, 7> all() { return { &w, &square, &width, &pole, &zero, &loop, &back }; }

            void slide (const Coefs& m)
            {
                w += m.w;
                square += m.square;
                width += m.width;
                pole += m.pole;
                zero += m.zero;
                loop += m.loop;
                back += m.back;
            }
        };

        // tan for 0 ... 0.75 (19.9 kHz at 88.2 kHz) within 0.0001 %
        static double tangent (double x)
        {
            const double q = x * x;
            return x * (10395.0 - q * (1260.0 - 21.0 * q)) / (10395.0 - q * (4725.0 - q * (210.0 - q)));
        }

        // The limit in the loop: value and slope at x
        void limit (const Voicing& v, double x, double& value, double& steep) const
        {
            const double a = x * (x > 0.0 ? v.high : v.low), q = a * a;
            const bool hard = character == Character::sting;
            const double inverse = 1.0 / (1.0 + (hard ? q * q : q)), root = std::sqrt (inverse);
            const double m = (1.0 - v.leak) * (hard ? std::sqrt (root) : root);
            value = x * (m + v.leak);
            steep = m * inverse + v.leak;
        }

        Character character = Character::burr;
        Coefs now, move;
        rung::LowCut inputCut, returnCut;
        rung::Random random;
        double rate = 88200.0, low = 0.0, slope = 0.0, tilt = 0.0, y = 0.0, last = 0.0, back = 0.0;
        bool fresh = true;
    };
}
