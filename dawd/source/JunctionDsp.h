#pragma once

// "Junction", a filter with four ways out for the voices of a modular synth,
// without engine or JUCE code. It runs at twice the sample rate.
//
// Two equal two-pole stages in a row, each with a low and a high output. The
// kind picks the way through them: low + low is the 24 dB low pass, the first
// low alone the 12 dB low pass, high + high the high pass, high + low the
// band pass. Peak takes damping away in both stages; at its end they sing on
// the cutoff.
//
// Only the way that carries the resonance limits, a little off centre, so
// without Peak the filter is linear at every level. The input runs into that
// limit too, against the resonance: Peak lowers the sound around the cutoff,
// less so when it is loud. The second stage takes about four times the level.
// Each stage is solved without a delay in its loop (trapezoidal rule).
//
// Return feeds the output back to the input, through a low cut and a soft
// limit.
//
// The numbers of the sound sit in Tuning.

#include "RungDsp.h"

namespace dawd::junction
{
    enum class Kind { low24, low12, high, band };

    struct Tuning
    {
        static constexpr double damping = 1.7410;      // of a stage without Peak
        static constexpr double resonance = 1.7433;    // what full Peak takes from it: a little more than there is
        static constexpr double against = 0.3437;      // share of the input in the resonance
        static constexpr double lead = 3.143e-6;       // seconds the damping is ahead
        static constexpr double limit1 = 1.7419, limit2 = 0.4546;       // how early the stages limit
        static constexpr double offset1 = 0.1519, offset2 = -0.1583;    // off centre
        static constexpr double leak = 0.1591;         // what passes the limit
        static constexpr double highLevel = 0.7504, level = 1.022;
        static constexpr double returnGain = 1.027, returnCutHz = 10.2, returnDrive = 3.32;   // of the output
        static constexpr double lowestHz = 5.0, highestHz = 13313.0;
        static constexpr double noise = 1.0e-5, nudge = 1.5e-4;   // something to start singing from

        // Treble of the output: (1 + zero s) / (1 + pole s), s = 1 at a quarter of 88.2 kHz
        struct Treble { double zero, pole; };
        static constexpr Treble treble (Kind k)
        {
            switch (k)
            {
                case Kind::low24: return { 0.3029, 2.2408 };
                case Kind::low12: return { 1.0493, 0.6805 };
                case Kind::high:  return { 0.0, 2.5338 };
                case Kind::band:  return { 0.0, 2.3724 };
            }

            return { 1.0, 1.0 };
        }
    };

    class Filter
    {
    public:
        void prepare (double oversampledRate, uint32_t seed = 0x4a756e63)
        {
            rate = oversampledRate;
            random.s = seed;
            returnCut.set (Tuning::returnCutHz, rate);
            setKind (kind);
            reset();
        }

        void reset()
        {
            first.reset();
            second.reset();
            returnCut.reset();
            back = x1 = y1 = 0.0;
            fresh = true;
        }

        void setKind (Kind k)
        {
            kind = k;
            const auto t = Tuning::treble (k);
            const double z = t.zero * rate / 88200.0, p = t.pole * rate / 88200.0;
            b0 = (1.0 + z) / (1.0 + p);
            b1 = (1.0 - z) / (1.0 + p);
            a1 = (1.0 - p) / (1.0 + p);
        }

        // Once per block of `steps` calls of process(), which slides there.
        // peak and feedback: 0 ... 1
        void control (double hz, double peak, double feedback, int steps)
        {
            const double w = pi * std::clamp (hz, Tuning::lowestHz, Tuning::highestHz) / rate;
            const double r = Tuning::resonance * std::clamp (peak, 0.0, 1.0);
            const double f = Tuning::returnGain * std::clamp (feedback, 0.0, 1.0);

            if (fresh || steps < 1)
            {
                angle = w;
                resonance = r;
                returned = f;
            }

            fresh = false;
            const double share = 1.0 / std::max (1, steps);
            slideAngle = (w - angle) * share;
            slideResonance = (r - resonance) * share;
            slideReturned = (f - returned) * share;
        }

        // bend: moves the cutoff for this sample, in semitones (FM)
        double process (double x, double bend = 0.0)
        {
            angle += slideAngle;
            resonance += slideResonance;
            returned += slideReturned;
            x += returned * back + Tuning::noise * random.next();

            const double w = bend == 0.0 ? angle
                                         : std::clamp (angle * std::exp2 (bend / 12.0), pi * Tuning::lowestHz / rate, pi * Tuning::highestHz / rate);
            const double warp = tangentOver (w), g = w * warp;
            const double c = g / (1.0 + (Tuning::damping - resonance) * 2.0 * rate * Tuning::lead * w);
            const double high = Tuning::highLevel * warp * warp;   // the low end of a high pass stays where it belongs
            double y = 0.0;

            if (kind == Kind::low24 || kind == Kind::low12)
            {
                y = first.process (x, g, c, resonance).low;

                if (kind == Kind::low24)
                    y = second.process (y, g, c, resonance).low;
            }
            else
            {
                const auto out = second.process (high * first.process (x, g, c, resonance).high, g, c, resonance);
                y = kind == Kind::high ? high * out.high : out.low;
            }

            y1 = b0 * y + b1 * x1 - a1 * y1;
            x1 = y;
            const double out = Tuning::level * y1;
            back = returned > 0.0 ? rung::limit (Tuning::returnDrive * returnCut.process (out)) / Tuning::returnDrive : 0.0;
            return out;
        }

    private:
        static constexpr double pi = filter::pi;

        // tan (x) / x for 0 ... 0.75 within 0.0001 %
        static double tangentOver (double x)
        {
            const double q = x * x;
            return (10395.0 - q * (1260.0 - 21.0 * q)) / (10395.0 - q * (4725.0 - q * (210.0 - q)));
        }

        class Stage
        {
        public:
            Stage (double limit, double offset) : drive (limit), rest (offset), restValue (std::tanh (offset))
            {
                scale = (1.0 - Tuning::leak) / (1.0 - restValue * restValue);
                overDrive = scale / drive;
            }

            void reset() { lowState = 0.0; bandState = band = last = Tuning::nudge; }

            struct Out { double low, high; };

            // g: of the integrators; c: g with the lead of the damping
            Out process (double x, double g, double c, double resonance)
            {
                // band * open - c resonance limited (band - against x) = goal
                const double open = 1.0 + c * (Tuning::damping + g), goal = bandState + c * (x - lowState);
                const double push = c * resonance, off = Tuning::against * x;
                const double before = band;
                double v = band + band - last;   // where it was heading
                last = before;

                if (push > 0.0)
                {
                    for (int i = 0; i < 8; ++i)
                    {
                        const double u = v - off, t = rung::limit (drive * u + rest);
                        const double value = overDrive * (t - restValue) + Tuning::leak * u;
                        const double steep = scale * (1.0 - t * t) + Tuning::leak;
                        const double step = (open * v - push * value - goal) / (open - push * steep);
                        v -= step;

                        if (std::abs (step) < 5.0e-4)   // the next step would be less than its square
                            break;
                    }
                }
                else
                {
                    v = goal / open;
                }

                band = v;
                const double high = (v - bandState) / g, low = lowState + g * v;
                bandState = 2.0 * v - bandState;
                lowState = 2.0 * low - lowState;
                return { low, high };
            }

        private:
            double drive, rest, restValue, scale = 1.0, overDrive = 1.0;
            double bandState = Tuning::nudge, lowState = 0.0, band = Tuning::nudge, last = Tuning::nudge;
        };

        Kind kind = Kind::low24;
        Stage first { Tuning::limit1, Tuning::offset1 }, second { Tuning::limit2, Tuning::offset2 };
        rung::LowCut returnCut;
        rung::Random random;
        double rate = 88200.0, angle = 0.0, resonance = 0.0, returned = 0.0, back = 0.0;
        double slideAngle = 0.0, slideResonance = 0.0, slideReturned = 0.0;
        double b0 = 1.0, b1 = 0.0, a1 = 0.0, x1 = 0.0, y1 = 0.0;
        bool fresh = true;
    };
}
