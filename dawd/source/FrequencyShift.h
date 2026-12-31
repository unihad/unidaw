#pragma once

// Phase splitter and quadrature oscillator for frequency shifting, without
// engine or JUCE dependencies. The splitter turns one signal into two that
// are a quarter turn apart from about 10 Hz to 20 kHz; with a cosine and a
// sine of the same frequency they give one sideband alone:
//
//   up   = i * cos + q * sin
//   down = i * cos - q * sin
//
// Two chains of eight first-order all-passes; made for a rate of 88.2 kHz
// and more (twice the sample rate), where their corners hold.

#include <algorithm>
#include <array>
#include <cmath>

namespace dawd::shift
{
    constexpr double pi = 3.14159265358979323846;

    struct Pair { double i = 0.0, q = 0.0; };

    class PhaseSplitter
    {
    public:
        void prepare (double rate)
        {
            // corners in Hz
            constexpr std::array<double, 8> forI { 5.25, 34.25, 102.34, 299.83, 823.24, 2444.38, 6525.66, 24152.74 };
            constexpr std::array<double, 8> forQ { 17.29, 60.14, 175.79, 496.55, 1412.34, 4052.73, 11362.06, 87331.16 };
            const double k = rate / pi;

            for (size_t n = 0; n < forI.size(); ++n)
            {
                a[n] = (forI[n] - k) / (forI[n] + k);
                b[n] = (forQ[n] - k) / (forQ[n] + k);
            }

            reset();
        }

        void reset()
        {
            stateI.fill (0.0);
            stateQ.fill (0.0);
        }

        Pair process (double x)
        {
            Pair p { x, x };

            for (size_t n = 0; n < a.size(); ++n)
            {
                p.i = step (a[n], p.i, stateI[n]);
                p.q = step (b[n], p.q, stateQ[n]);
            }

            return p;
        }

    private:
        static double step (double c, double x, double& s)
        {
            const double y = c * x + s;
            s = x - c * y;
            return y;
        }

        std::array<double, 8> a {}, b {}, stateI {}, stateQ {};
    };

    // Phase of a free-running oscillator in turns; the frequency may be negative
    class Phase
    {
    public:
        void reset (double turns = 0.0) { at = turns; }

        double advance (double cyclesPerSample)
        {
            const double now = at;
            at += cyclesPerSample;
            at -= std::floor (at);
            return now;
        }

    private:
        double at = 0.0;
    };
}
