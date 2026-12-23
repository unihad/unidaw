#pragma once

// Signal path of the built-in "Encore" (tape and analog echo in seven
// machines) without engine or JUCE dependencies (the plugin in Encore.cpp
// wraps it; an offline harness can run it on raw samples).
//
//   in -> Push -> + -> Thin -> machine, Dark -> (diffuser) -> line 1 ----+--> + --> limit -> machine filter -> Level -> Blend -> out
//    |            ^                                                      |    ^                                         ^
//    |            |                                                      |    |                                         |
//    |            +---- Repeats <-- line 2 <-- Repeats <-- filter, Dark -+    |                                         |
//    |                                |                                       |                                         |
//    |                                +---------------------------------------+                                         |
//    +-- dry, untouched ------------------------------------------------------------------------------------------------+
//
// machine = front filter -> level control -> curve -> limit -> back filter.
// Two of the machines have the part from the level control on behind the
// lines instead (`late`): there the repeats stay clean and only what is heard
// is levelled.
//
// Two lines in series make the repeats: the odd ones leave line 1, the even
// ones line 2. Only the way into line 1 goes through the machine, so every
// second repeat gets its colour once more. Layout Spread moves the two lines a
// few ms apart, left against right; Bounce plays line 1 left and line 2
// right. A machine is one record of numbers (Style): filters, level control,
// curve, the laws of the two tone knobs, and how the delay wanders. The wander
// moves only what is heard, not the loop, and is the same in every render.
// Machine and limit run at twice the sample rate; the lines make up for the
// latency of that, so the plugin has none. The shortest delay is about
// 1 ms (Haze: 60 ms).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "FilterCore.h"

namespace dawd::encore
{
    constexpr double pi = 3.14159265358979323846;

    inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }

    // One filter; the shelves are first order
    struct Eq
    {
        enum Kind { off, highPass1, highPass2, lowShelf, highShelf, bell, lowPass2 };

        Kind kind = off;
        double hz = 1000.0, db = 0.0, q = 0.7;
    };

    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0, s1 = 0.0, s2 = 0.0;

        double process (double x)
        {
            const double y = b0 * x + s1;
            s1 = b1 * x - a1 * y + s2;
            s2 = b2 * x - a2 * y;
            return y;
        }

        void reset() { s1 = s2 = 0.0; }

        void set (const Eq& e, double rate)
        {
            const double k = std::tan (pi * std::min (e.hz / rate, 0.49)), kk = k * k;

            switch (e.kind)
            {
                case Eq::off:         put (1.0, 0.0, 0.0, 1.0, 0.0, 0.0); break;
                case Eq::highPass1:   put (1.0, -1.0, 0.0, k + 1.0, k - 1.0, 0.0); break;
                case Eq::highPass2:   put (1.0, -2.0, 1.0, 1.0 + k / e.q + kk, 2.0 * (kk - 1.0), 1.0 - k / e.q + kk); break;
                case Eq::lowPass2:    put (kk, 2.0 * kk, kk, 1.0 + k / e.q + kk, 2.0 * (kk - 1.0), 1.0 - k / e.q + kk); break;
                case Eq::lowShelf:    { const double a = dbToGain (e.db); put (1.0 + a * k, a * k - 1.0, 0.0, k + 1.0, k - 1.0, 0.0); break; }
                case Eq::highShelf:   { const double a = dbToGain (e.db); put (a + k, k - a, 0.0, k + 1.0, k - 1.0, 0.0); break; }
                case Eq::bell:
                {
                    const double a = std::pow (10.0, e.db / 40.0);
                    put (1.0 + k * a / e.q + kk, 2.0 * (kk - 1.0), 1.0 - k * a / e.q + kk,
                         1.0 + k / (a * e.q) + kk, 2.0 * (kk - 1.0), 1.0 - k / (a * e.q) + kk);
                    break;
                }
            }
        }

    private:
        void put (double n0, double n1, double n2, double d0, double d1, double d2)
        {
            b0 = n0 / d0;
            b1 = n1 / d0;
            b2 = n2 / d0;
            a1 = d1 / d0;
            a2 = d2 / d0;
        }
    };

    using Filter = std::array<Eq, 6>;

    // Law of a tone knob: corner and depth of its shelf at 1/8, 1/4, 1/2, 3/4
    // and full
    struct Shelf { double hz, db; };
    using ShelfLaw = std::array<Shelf, 5>;
    constexpr ShelfLaw noShelf { { { 1000.0, 0.0 }, { 1000.0, 0.0 }, { 1000.0, 0.0 }, { 1000.0, 0.0 }, { 1000.0, 0.0 } } };

    inline Shelf shelfAt (const ShelfLaw& law, double v)
    {
        constexpr std::array<double, 5> at { 0.125, 0.25, 0.5, 0.75, 1.0 };

        if (v <= at[0])
            return { law[0].hz, law[0].db * std::max (0.0, v) / at[0] };

        size_t i = 1;

        while (i < at.size() - 1 && v > at[i])
            ++i;

        const double f = std::min (1.0, (v - at[i - 1]) / (at[i] - at[i - 1]));
        return { law[i - 1].hz * std::pow (law[i].hz / law[i - 1].hz, f), law[i - 1].db + f * (law[i].db - law[i - 1].db) };
    }

    // Gain (1 + (level / onset)^knee)^(-amount / knee), reached with attack
    // and release; tilt makes it listen more to one half of the wave. With
    // `fromOutput` the level is read behind the gain: a deep change then
    // comes faster than a small one
    struct Control { double onset, knee, amount, tilt, attackMs, releaseMs; bool fromOutput = false; };

    // Straight up to `linear`, then bending towards linear + room (roundness
    // `bend`), plus an even part that stops growing with `evenEnd` (above
    // `evenHz` only: the difference tones below it stay out); behind it a
    // limit with its own roundness
    struct Curve { double linear, room, bend, even, evenEnd, limit, limitBend, evenHz = 0.0; };

    struct Wow
    {
        enum Kind { none, random, triangle };

        Kind kind;
        double rangeMs;     // from end to end
        double speed;       // random: ms per second, triangle: Hz
        double shared;      // part of the right side that follows the left
        double offsetMs;    // middle of the way, on top of Time
        double roundMs;     // extra time on the way back to the input
    };

    struct Style
    {
        const char* name;
        Filter front;
        Control control;
        Curve curve;
        double backDb;
        Filter back;                    // behind the curve
        double wayDb;
        Filter way;                     // between the lines
        double outDb;
        Filter out;
        ShelfLaw dark, darkOut;         // in both lines / once more at the output
        ShelfLaw thin, thinOut;
        std::array<double, 9> lift;     // dB at the input per 3 dB of Drive
        std::array<double, 9> drive;    // dB into the curve and back behind it
        double lineLimit;               // line 2 takes no more than this, and the output of both lines
        bool late;                      // level control, curve and limit behind the lines instead of in front
        Wow wow;
        double loopBend = 12.0;         // roundness of the limit into line 2: lower = the repeats lose more when loud
    };

    constexpr double maxTimeMs = 2500.0;

    // Every measured or fitted number in one place
    struct Tuning
    {
        std::array<Style, 7> styles { {
            // --- styles ---
            { "Clean Reel",
              { { { Eq::highPass1, 5.0, 0.0, 0.7 }, { Eq::bell, 4266.0, 4.0, 0.7067 }, { Eq::highShelf, 1835.0, -4.034, 0.7 }, { Eq::lowPass2, 8616.0, 0.0, 3.0 } } },
              { 1.0, 1.5, 0.0, 0.0, 10.0, 80.0 }, { 0.325, 5.657, 1.504, 0.0, 0.5, 1.44, 30.0 },
              -1.471, { { { Eq::highShelf, 1.6e+04, 14.49, 0.7 }, { Eq::lowPass2, 1.988e+04, 0.0, 2.0 }, { Eq::bell, 8610.0, -16.11, 1.217 }, { Eq::bell, 4526.0, -4.785, 0.6594 }, { Eq::highPass1, 9.247, 0.0, 0.7 } } },
              0.01968, { { { Eq::highShelf, 1503.0, -2.0, 0.7 } } },
              -1.521, { {  } },
              { { { 1578.0, -2.28 }, { 1447.0, -4.44 }, { 1210.0, -8.78 }, { 1012.0, -12.98 }, { 846.0, -16.93 } } }, noShelf,
              { { { 88.1, -59.9 }, { 180.4, -59.9 }, { 399.4, -59.9 }, { 661.3, -59.9 }, { 972.3, -59.9 } } }, noShelf,
              { 0.0, -6.572e-07, 0.1, 0.1, 0.3, 0.7, 1.4, 3.8, 5.8 },
              { 0.0, 2.907, 5.714, 8.773, 11.63, 14.49, 17.04, 18.05, 19.45 },
              1.45, false,
              { Wow::none, 0.0, 0.0, 0.0, 0.0, 0.0 } },
            { "Valve Loop",
              { { { Eq::highPass1, 46.96, 0.0, 0.7 }, { Eq::bell, 3914.0, 10.32, 0.4927 }, { Eq::highShelf, 4595.0, -24.0, 0.7 }, { Eq::lowPass2, 7230.0, 0.0, 1.853 } } },
              { 2.831, 1.394, 1.2, 0.6435, 10.0, 80.0 }, { 0.04257, 1.436, 1.663, 0.2505, 1.459, 0.5697, 30.0 },
              2.417, { { { Eq::highPass1, 4.753, 0.0, 0.7 }, { Eq::highShelf, 467.2, -4.982, 0.7 }, { Eq::lowPass2, 1.224e+04, 0.0, 2.0 }, { Eq::bell, 7388.0, -13.18, 0.3477 }, { Eq::bell, 117.1, -3.333, 0.3953 } } },
              0.3045, { { { Eq::highShelf, 1489.0, 0.3362, 0.7 }, { Eq::bell, 217.4, 0.2913, 0.7762 }, { Eq::lowPass2, 2.092e+04, 0.0, 0.3 }, { Eq::highPass2, 11.13, 0.0, 0.4 }, { Eq::bell, 2773.0, -0.8463, 1.256 }, { Eq::bell, 736.2, -0.8824, 2.413 } } },
              -1.522, { { { Eq::lowPass2, 1.321e+04, 0.0, 1.29 }, { Eq::lowPass2, 5540.0, 0.0, 0.7766 }, { Eq::highPass1, 20.76, 0.0, 0.7 }, { Eq::bell, 384.6, 1.957, 1.779 }, { Eq::bell, 116.8, 2.777, 0.4426 }, { Eq::highShelf, 819.3, 5.222, 0.7 } } },
              { { { 879.0, -2.31 }, { 810.0, -4.51 }, { 668.0, -8.8 }, { 571.0, -13.55 }, { 480.0, -18.06 } } }, noShelf,
              { { { 112.1, -59.9 }, { 205.4, -59.9 }, { 423.9, -59.9 }, { 683.7, -59.9 }, { 970.6, -59.9 } } }, { { { 96.8, -59.9 }, { 192.0, -59.9 }, { 448.2, -59.9 }, { 747.5, -60.0 }, { 1071.0, -60.0 } } },
              { 0.0, -0.1039, -0.1035, -0.1067, 0.0895, 1.182, 3.173, 5.758, 8.723 },
              { 0.0, 3.27, 6.436, 9.494, 12.35, 14.72, 16.2, 17.57, 18.57 },
              2.76, true,
              { Wow::random, 1.42, 1.79, 1.0, 1.5, 1.4 }, 1.711 },
            { "Drum Heads",
              { { { Eq::highPass1, 5.0, 0.0, 0.7 }, { Eq::bell, 1186.0, 5.703, 0.1634 }, { Eq::highShelf, 3683.0, -24.0, 0.7 }, { Eq::lowPass2, 6404.0, 0.0, 1.268 } } },
              { 1.0, 1.5, 0.0, 0.0, 10.0, 80.0 }, { 0.1592, 2.756, 1.468, 0.0, 0.5, 1.783, 8.69 },
              -5.515, { { { Eq::highPass1, 101.0, 0.0, 0.7 }, { Eq::highShelf, 200.0, 1.264, 0.7 }, { Eq::lowPass2, 1.994e+04, 0.0, 2.0 }, { Eq::bell, 7310.0, -14.16, 0.7339 }, { Eq::bell, 1194.0, -1.727, 0.3429 } } },
              -0.03686, { { { Eq::highShelf, 2009.0, -17.32, 0.7 }, { Eq::lowPass2, 1.821e+04, 0.0, 0.3 } } },
              1.229, { { { Eq::lowPass2, 4411.0, 0.0, 0.6876 }, { Eq::lowPass2, 8070.0, 0.0, 1.257 }, { Eq::bell, 138.5, 0.3607, 0.9525 } } },
              { { { 1715.0, -0.65 }, { 1726.0, -1.42 }, { 1464.0, -3.1 }, { 1188.0, -4.44 }, { 1008.0, -6.05 } } }, noShelf,
              { { { 289.8, -3.35 }, { 387.9, -6.04 }, { 619.7, -9.65 }, { 875.6, -12.6 }, { 1190.0, -15.57 } } }, noShelf,
              { 0.0, 0.2002, 0.6998, 1.7, 3.9, 6.5, 9.9, 11.7, 11.7 },
              { 0.0, 2.933, 5.566, 7.942, 9.12, 10.46, 11.0, 12.37, 15.54 },
              1.0, false,
              { Wow::random, 0.955, 7.63, 0.0, 0.22, 1.1 } },
            { "Worn Cassette",
              { { { Eq::highPass1, 41.67, 0.0, 0.7 }, { Eq::bell, 9890.0, 29.5, 1.05 }, { Eq::highShelf, 1.544e+04, 17.98, 0.7 }, { Eq::lowPass2, 3850.0, 0.0, 1.91 } } },
              { 1.383, 1.671, 1.124, 0.3732, 5.798, 48.0 }, { 0.0, 29.0, 2.0, 0.0, 0.5, 1.325, 30.0 },
              -2.093, { { { Eq::highPass1, 4.0, 0.0, 0.7 }, { Eq::highShelf, 536.1, 2.182, 0.7 }, { Eq::lowPass2, 1.973e+04, 0.0, 2.0 }, { Eq::bell, 9832.0, -24.0, 1.269 }, { Eq::bell, 3901.0, -14.0, 0.8814 } } },
              -0.004941, { { { Eq::highShelf, 5383.0, 0.9789, 0.7 }, { Eq::bell, 1866.0, 0.0874, 3.0 }, { Eq::lowPass2, 1.839e+04, 0.0, 0.4079 } } },
              -4.997, { { { Eq::lowShelf, 15.41, 9.367, 0.7 }, { Eq::bell, 47.75, -1.401, 0.5873 }, { Eq::bell, 1164.0, 1.783, 0.3956 }, { Eq::highShelf, 1912.0, 5.557, 0.7 }, { Eq::highPass1, 4.0, 0.0, 0.7 }, { Eq::lowPass2, 1.874e+04, 0.0, 1.685 } } },
              { { { 4005.0, -2.27 }, { 3536.0, -3.95 }, { 3028.0, -8.51 }, { 2574.0, -14.26 }, { 2173.0, -17.42 } } }, noShelf,
              { { { 209.8, -5.22 }, { 297.8, -9.76 }, { 496.1, -18.37 }, { 736.2, -25.09 }, { 1026.0, -28.73 } } }, noShelf,
              { 0.0, 0.2983, 1.095, 3.292, 7.584, 11.87, 11.86, 11.84, 11.81 },
              { 0.0, 2.99, 5.482, 7.268, 6.958, 6.407, 10.16, 13.15, 16.15 },
              1.6, false,
              { Wow::random, 0.947, 3.14, 0.626, 0.2, 0.8 } },
            { "Bucket Chips",
              { { { Eq::highPass1, 17.37, 0.0, 0.7 }, { Eq::bell, 7356.0, -24.0, 3.579 }, { Eq::highShelf, 2976.0, -24.0, 0.7 }, { Eq::lowPass2, 2552.0, 0.0, 1.82 } } },
              { 1.0, 1.5, 0.0, 0.0, 10.0, 80.0 }, { 0.0, 1.325, 2.232, 0.07828, 0.5805, 1.296, 7.726 },
              -0.5406, { { { Eq::highPass1, 10.59, 0.0, 0.7 }, { Eq::highShelf, 1.588e+04, 13.82, 0.7 }, { Eq::lowPass2, 1.991e+04, 0.0, 2.0 }, { Eq::bell, 2729.0, -5.505, 0.9044 }, { Eq::bell, 1.6e+04, 17.78, 0.6327 } } },
              0.024, { { { Eq::highShelf, 4377.0, -13.56, 0.7 }, { Eq::lowPass2, 1.748e+04, 0.0, 0.6546 } } },
              -2.541, { { { Eq::lowPass2, 2442.0, 0.0, 0.6938 }, { Eq::lowPass2, 4136.0, 0.0, 1.156 }, { Eq::highPass1, 20.55, 0.0, 0.7 }, { Eq::bell, 4796.0, -7.377, 1.152 }, { Eq::bell, 42.81, 1.283, 0.7593 }, { Eq::highShelf, 9638.0, 14.53, 0.7 } } },
              { { { 3976.0, -0.83 }, { 3874.0, -1.78 }, { 3145.0, -3.31 }, { 2618.0, -4.84 }, { 2190.0, -6.35 } } }, { { { 3931.0, -0.82 }, { 3229.0, -1.24 }, { 2934.0, -2.83 }, { 2520.0, -4.41 }, { 2141.0, -5.98 } } },
              { { { 112.4, -59.9 }, { 206.6, -59.9 }, { 428.9, -59.9 }, { 693.9, -59.9 }, { 1011.0, -59.9 } } }, { { { 188.6, -3.18 }, { 304.7, -4.21 }, { 577.2, -4.97 }, { 892.8, -5.28 }, { 1259.0, -5.43 } } },
              { 0.0, 0.2, 0.4, 1.1, 3.3, 7.5, 11.9, 11.9, 11.9 },
              { 0.0, 2.76, 5.519, 8.428, 9.836, 10.06, 10.09, 13.1, 16.12 },
              1.15, false,
              { Wow::triangle, 2.54, 0.8102, 1.0, 0.0, 0.73 } },
            { "Haze",
              { { { Eq::highPass1, 22.43, 0.0, 0.7 }, { Eq::lowPass2, 1.8e+04, 0.0, 0.7 } } },
              { 0.6578, 5.848, 2.78, 0.0, 8.977, 41.6, true }, { 0.02122, 1.449, 2.118, 0.2477, 0.6087, 0.8822, 14.29, 106.1 },
              0.1104, { { { Eq::highPass1, 4.0, 0.0, 0.7 }, { Eq::highShelf, 1.6e+04, 3.371, 0.7 }, { Eq::lowPass2, 1.885e+04, 0.0, 2.0 }, { Eq::bell, 30.0, 1.618, 0.809 }, { Eq::bell, 8802.0, -22.04, 1.27 } } },
              0.02743, { { { Eq::highShelf, 2644.0, -2.926, 0.7 }, { Eq::bell, 7983.0, 0.3805, 3.0 }, { Eq::lowPass2, 2.036e+04, 0.0, 0.3924 } } },
              -3.065, { { { Eq::lowPass2, 3781.0, 0.0, 0.9303 }, { Eq::lowPass2, 8804.0, 0.0, 2.0 }, { Eq::highPass1, 14.47, 0.0, 0.7 }, { Eq::bell, 34.12, -0.9057, 1.338 }, { Eq::bell, 86.9, 4.037, 0.3518 }, { Eq::highShelf, 2640.0, -4.352, 0.7 } } },
              { { { 3072.0, -2.42 }, { 2717.0, -4.61 }, { 2107.0, -7.63 }, { 1668.0, -9.78 }, { 1324.0, -10.73 } } }, { { { 300.0, 0.0 }, { 1175.0, 0.0 }, { 1.21e+04, -4.28 }, { 1.184e+04, -24.0 }, { 8847.0, -24.0 } } },
              { { { 88.1, -59.9 }, { 180.0, -59.9 }, { 417.4, -59.9 }, { 682.1, -59.9 }, { 801.7, -59.9 } } }, { { { 65.0, -59.9 }, { 135.2, -59.9 }, { 351.4, -59.9 }, { 670.0, -59.9 }, { 1258.0, -59.9 } } },
              { 0.0, -0.00531, 0.1958, 0.6931, 2.582, 6.77, 11.94, 11.93, 11.89 },
              { 0.0, 3.005, 5.804, 8.857, 10.52, 10.97, 10.44, 13.61, 16.8 },
              0.8, false,
              { Wow::random, 6.35, 3.49, 0.0, 8.0, 0.73 } },
            { "Radio",
              { { { Eq::highPass2, 44.4, 0.0, 0.7 }, { Eq::highPass1, 22.78, 0.0, 0.7 }, { Eq::bell, 1806.0, 12.73, 0.2696 }, { Eq::highShelf, 331.7, 8.801, 0.7 }, { Eq::lowPass2, 1.052e+04, 0.0, 1.071 } } },
              { 1.713, 6.374, 0.9994, 0.0006565, 1.62, 125.0 }, { 2.0, 20.0, 2.0, 0.0, 0.5, 30.0, 15.07 },
              -22.84, { { { Eq::highPass1, 38.19, 0.0, 0.7 }, { Eq::highShelf, 1.6e+04, 13.22, 0.7 }, { Eq::lowPass2, 1.945e+04, 0.0, 2.0 }, { Eq::bell, 72.51, -1.746, 1.046 }, { Eq::bell, 1.023e+04, -8.24, 0.4949 } } },
              0.02121, { { { Eq::highShelf, 4389.0, -5.249, 0.7 }, { Eq::lowPass2, 1.779e+04, 0.0, 0.7653 } } },
              1.674, { { { Eq::highPass2, 160.8, 0.0, 0.3 }, { Eq::bell, 2092.0, 5.433, 0.3 }, { Eq::bell, 1417.0, 3.948, 0.6143 }, { Eq::highShelf, 1.6e+04, 12.63, 0.7 }, { Eq::lowShelf, 680.6, -8.362, 0.7 } } },
              { { { 5017.0, -2.02 }, { 4511.0, -3.72 }, { 3637.0, -6.64 }, { 2958.0, -8.89 }, { 2423.0, -10.68 } } }, { { { 4321.0, 0.8 }, { 4173.0, 1.44 }, { 4001.0, 2.73 }, { 3833.0, 3.94 }, { 3642.0, 5.06 } } },
              { { { 639.5, -1.18 }, { 801.5, -2.09 }, { 1106.0, -3.82 }, { 1407.0, -5.49 }, { 1740.0, -7.14 } } }, { { { 1432.0, -0.75 }, { 1384.0, -1.49 }, { 1468.0, -3.13 }, { 1689.0, -4.78 }, { 1988.0, -6.42 } } },
              { 0.0, 3.0, 6.1, 7.6, 7.5, 7.5, 7.5, 7.6, 7.6 },
              { 0.0, 0.024, -0.052, 0.7475, 3.147, 6.145, 9.144, 12.86, 16.69 },
              25.0, true,
              { Wow::none, 0.0, 0.0, 0.0, 0.0, 0.73 } }
            // --- end ---
        } };

        double offsetMs = 0.18;                 // a repeat comes this much after Time
        double spreadMs = 4.0, crossMs = 10.0;  // Layout Spread: where line 1 is heard, and line 2 from there
        double slideSeconds = 0.5;              // Slide on: how fast a new Time is reached
        double fadeMs = 10.0;                   // Slide off: from the old Time to the new one
        double levelMs = 5.0;                   // all other knobs
        double wowCornerHz = 1.5, cornerMs = 5.0;   // rounding of the triangle / of the random way
        double diffusion = 0.3;                // Haze only
        std::array<std::array<double, 4>, 2> diffuserMs { { { 17.27, 14.22, 10.55, 8.68 }, { 18.62, 15.44, 10.82, 19.26 } } };
    };

    constexpr int hazeStyle = 5;

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    enum class Layout { stereo, spread, bounce };

    // Settings of the knobs
    struct Settings
    {
        double timeMs = 300.0;
        int style = 0;
        Layout layout = Layout::stereo;
        bool slide = false;
        double repeats = 0.3;      // 1 = every repeat about as loud as the one before
        double driveDb = 0.0;      // 0 .. 24
        double thin = 0.0;         // 0 .. 1
        double dark = 0.0;         // 0 .. 1
        double pushDb = 0.0, levelDb = 0.0;   // the delay only
        double blend = 0.5;        // 0 dry .. 1 delay, equal power
    };

    // Filters of one kind in a row
    struct Chain
    {
        std::array<Biquad, 6> sections;
        int count = 0;

        void set (const Filter& f, double rate)
        {
            count = 0;

            for (auto& e : f)
                if (e.kind != Eq::off)
                    sections[(size_t) count++].set (e, rate);
        }

        void reset()
        {
            for (auto& s : sections)
                s.reset();
        }

        double process (double x)
        {
            for (int i = 0; i < count; ++i)
                x = sections[(size_t) i].process (x);

            return x;
        }
    };

    // Level control, curve and limit
    class Machine
    {
    public:
        void set (const Style& s, double rate)
        {
            control = s.control;
            curve = s.curve;
            attack = 1.0 - std::exp (-1000.0 / (control.attackMs * rate));
            release = 1.0 - std::exp (-1000.0 / (control.releaseMs * rate));
            evenFilter.set ({ curve.evenHz > 0.0 ? Eq::highPass2 : Eq::off, curve.evenHz, 0.0, 0.7071 }, rate);
        }

        void reset()
        {
            gain = 1.0;
            evenFilter.reset();
        }

        // `back` is the gain between the curve and the limit
        double process (double x, double back)
        {
            if (control.amount > 0.0)
            {
                const double level = std::abs (x) * (x < 0.0 ? 1.0 - control.tilt : 1.0 + control.tilt) * (control.fromOutput ? gain : 1.0);
                const double goal = std::pow (1.0 + std::pow (level / control.onset, control.knee), -control.amount / control.knee);
                gain += (goal - gain) * (goal < gain ? attack : release);
                x *= gain;
            }

            const double a = std::abs (x), over = a - curve.linear, e = a * curve.evenEnd;
            double y = over > 0.0 ? std::copysign (curve.linear + bent (over, curve.room, curve.bend), x) : x;

            if (curve.even != 0.0)
                y += evenFilter.process (curve.even * x * x / (1.0 + e * e));

            return bent (y * back, curve.limit, curve.limitBend);
        }

        // Bends towards +-room
        static double bent (double v, double room, double bend)
        {
            const double r = std::abs (v) / room;
            return r < 0.005 ? v : v / std::pow (1.0 + std::pow (r, bend), 1.0 / bend);
        }

    private:

        Control control {};
        Curve curve {};
        Biquad evenFilter;
        double gain = 1.0, attack = 1.0, release = 1.0;
    };

    class AllPass
    {
    public:
        void prepare (double ms, double rate)
        {
            line.assign ((size_t) std::max (1L, std::lround (ms * 0.001 * rate)), 0.0);
            pos = 0;
        }

        void reset() { std::fill (line.begin(), line.end(), 0.0); }

        double process (double x, double g)
        {
            auto& cell = line[(size_t) pos];
            const double old = cell, v = x + g * old;
            cell = v;
            pos = pos + 1 < (int) line.size() ? pos + 1 : 0;
            return old - g * v;
        }

    private:
        std::vector<double> line;
        int pos = 0;
    };

    class Line
    {
    public:
        static constexpr double shortest = 3.0;

        void prepare (double samples)
        {
            size = 1;

            while (size < (int) samples + 16)
                size *= 2;

            cells.assign ((size_t) size, 0.0);
            write = 0;
        }

        void reset() { std::fill (cells.begin(), cells.end(), 0.0); }

        void push (double x)
        {
            write = (write + 1) & (size - 1);
            cells[(size_t) write] = x;
        }

        // `distance` samples behind the newest one: curve through six samples
        double at (double distance) const
        {
            distance = std::clamp (distance, shortest, (double) size - 8.0);
            const int whole = (int) distance;
            const double t = distance - whole;

            if (t < 1.0e-9)
                return cell (whole);

            const double a = t + 2.0, b = t + 1.0, c = t - 1.0, d = t - 2.0, e = t - 3.0;
            return -cell (whole - 2) * b * t * c * d * e / 120.0 + cell (whole - 1) * a * t * c * d * e / 24.0
                 - cell (whole) * a * b * c * d * e / 12.0 + cell (whole + 1) * a * b * t * d * e / 12.0
                 - cell (whole + 2) * a * b * t * c * e / 24.0 + cell (whole + 3) * a * b * t * c * d / 120.0;
        }

    private:
        double cell (int back) const { return cells[(size_t) ((write - back) & (size - 1))]; }

        std::vector<double> cells;
        int size = 1, write = 0;
    };

    // Random way: straight to one random place after the other
    class Wander
    {
    public:
        void start (std::uint32_t s)
        {
            seed = s;
            place = goal = smooth = 0.0;
        }

        double next (double range, double step, double corner)
        {
            if (std::abs (goal - place) <= step)
            {
                place = goal;
                seed = seed * 1664525u + 1013904223u;
                goal = range * ((seed >> 8) / 16777216.0 - 0.5);
            }
            else
                place += goal > place ? step : -step;

            return smooth += (place - smooth) * corner;
        }

    private:
        std::uint32_t seed = 1;
        double place = 0.0, goal = 0.0, smooth = 0.0;
    };

    class Processor
    {
    public:
        void prepare (double sampleRate, int numChannels)
        {
            rate = sampleRate;
            channels.assign ((size_t) std::max (1, numChannels), {});
            const double longest = (maxTimeMs + 40.0) * 0.001 * rate;

            for (size_t i = 0; i < channels.size(); ++i)
            {
                channels[i].first.prepare (longest);
                channels[i].second.prepare (longest);

                for (size_t k = 0; k < 4; ++k)
                    channels[i].diffuser[k].prepare (tuning().diffuserMs[i & 1][k], rate);
            }

            style = -1;
            reset();
        }

        void reset()
        {
            for (size_t i = 0; i < channels.size(); ++i)
            {
                channels[i].reset();
                channels[i].wander.start (7u + 4021u * (std::uint32_t) i);
            }

            swing = 0.0;
            swingPhase = 0.3;
            fade = 1.0;
            untilUpdate = 0;
            fresh = true;
        }

        void setSettings (const Settings& s)
        {
            settings = s;
            settings.timeMs = std::clamp (s.timeMs, 0.0, maxTimeMs);
            settings.style = std::clamp (s.style, 0, (int) tuning().styles.size() - 1);
            settings.driveDb = std::clamp (s.driveDb, 0.0, 24.0);
            settings.thin = std::clamp (s.thin, 0.0, 1.0);
            settings.dark = std::clamp (s.dark, 0.0, 1.0);
            settings.blend = std::clamp (s.blend, 0.0, 1.0);
        }

        // In place; at most as many channels as prepared
        void process (float* const* data, int numChannels, int numSamples)
        {
            const int chans = std::min (numChannels, (int) channels.size());

            if (chans < 1)
                return;

            const auto& t = tuning();
            const auto& s = t.styles[(size_t) settings.style];
            const double drive = settings.driveDb / 3.0, quarter = pi / 2.0;
            const size_t step = (size_t) std::min (7, (int) drive);
            const auto table = [&] (const std::array<double, 9>& v) { return v[step] + (drive - (double) step) * (v[step + 1] - v[step]); };
            const Levels goal { dbToGain (settings.pushDb + table (s.lift)), dbToGain (table (s.drive)), settings.repeats, settings.thin, settings.dark,
                                dbToGain (settings.levelDb + s.outDb) * std::sin (settings.blend * quarter),
                                settings.blend >= 1.0 ? 0.0 : std::cos (settings.blend * quarter) };
            const double amount = 1.0 - std::exp (-1000.0 / (t.levelMs * rate)), time = std::max (settings.timeMs, shortestMs (t, s, settings.style == hazeStyle));
            const double slide = 1.0 - std::exp (-1.0 / (t.slideSeconds * rate)), fadeStep = 1000.0 / (t.fadeMs * rate), perMs = 0.001 * rate;
            const double wowCorner = 1.0 - std::exp (-2.0 * pi * t.wowCornerHz / rate), corner = 1.0 - std::exp (-1000.0 / (t.cornerMs * rate));
            const double backGain = dbToGain (s.backDb), wayGain = dbToGain (s.wayDb);
            const bool bounce = settings.layout == Layout::bounce && chans > 1, spread = settings.layout == Layout::spread && chans > 1;
            constexpr double lateBy = filter::Oversampler::latencySamples;
            const bool haze = settings.style == hazeStyle;

            if (std::exchange (fresh, false))
            {
                now = goal;
                here = from = time;
            }

            if (settings.style != style)
            {
                style = settings.style;
                untilUpdate = 0;

                for (auto& c : channels)
                {
                    c.machine.set (s, 2.0 * rate);
                    c.front.set (s.front, 2.0 * rate);
                    c.back.set (s.back, 2.0 * rate);
                    c.backLoop.set (s.back, rate);
                    c.way.set (s.way, rate);
                    c.out.set (s.out, rate);
                    c.reset();      // what the machine before left in the lines has another level
                }
            }

            for (int i = 0; i < numSamples; ++i)
            {
                now.slide (goal, amount);

                if (--untilUpdate < 0)
                {
                    untilUpdate = 31;
                    updateTone (s);
                }

                // Time: glide there, or fade over to it
                if (settings.slide)
                {
                    here += (time - here) * slide;
                    fade = 1.0;
                }
                else if (fade < 1.0)
                    fade = std::min (1.0, fade + fadeStep);
                else if (here != time)
                {
                    from = std::exchange (here, time);
                    fade = 0.0;
                }

                // the machine's own movement, in ms; every side has a way of its own
                double left = 0.0;

                if (s.wow.kind == Wow::triangle)
                {
                    swingPhase += s.wow.speed / rate;
                    swingPhase -= std::floor (swingPhase);
                    swing += (s.wow.rangeMs * (0.5 - 2.0 * std::abs (swingPhase - 0.5)) - swing) * wowCorner;
                }

                const double mono = bounce ? std::sqrt (0.5) * (data[0][i] + data[1][i]) : 0.0;

                for (int c = 0; c < chans; ++c)
                {
                    auto& st = channels[(size_t) c];
                    const double in = data[c][i], side = (c & 1) ? 1.0 : -1.0;
                    double move = t.offsetMs;

                    if (s.wow.kind == Wow::triangle)
                        move += s.wow.offsetMs + swing;
                    else if (s.wow.kind == Wow::random)
                    {
                        const double own = st.wander.next (s.wow.rangeMs, s.wow.speed / rate, corner);

                        if (c == 0)
                            left = own;

                        move += s.wow.offsetMs + (c == 0 ? own : s.wow.shared * left + (1.0 - s.wow.shared) * own);
                    }

                    const double shift = spread ? side * t.spreadMs : 0.0, cross = spread ? -side * t.crossMs : 0.0;
                    const double extra = haze ? st.diffuserMs (t, c) : 0.0;
                    const auto read = [&] (const Line& line, double more, double less) {
                        const double v = line.at (exact ((here + more) * perMs, s) - less);
                        return fade >= 1.0 ? v : fade * v + (1.0 - fade) * line.at (exact ((from + more) * perMs, s) - less);
                    };

                    // The loop runs at Time; only what is heard moves
                    const double back = read (st.second, s.wow.roundMs, 1.0), two = read (st.second, move + shift + cross, 1.0 + lateBy);
                    const double x = (bounce ? (c == 0 ? mono : 0.0) : in) * now.lift + now.repeats * (s.late ? st.backLoop.process (back) * backGain : back);
                    double u = st.oversampler.process (x, [&] (double v) {
                        v = st.front.process (st.thin.process (v));

                        if (! s.late)
                            v = st.back.process (st.machine.process (v * now.drive, 1.0 / now.drive)) * backGain;

                        return st.dark.process (v);
                    });

                    if (haze)
                        for (auto& a : st.diffuser)
                            u = a.process (u, t.diffusion);

                    st.first.push (u);
                    const double one = read (st.first, -extra, filter::Oversampler::latencySamples);
                    st.second.push (Machine::bent (st.darkWay.process (st.way.process (one)) * wayGain * (bounce ? 1.0 : now.repeats), s.lineLimit, s.loopBend));
                    st.one = read (st.first, move + shift - extra, filter::Oversampler::latencySamples + lateBy);
                    st.two = two;
                    st.in = in;
                }

                for (int c = 0; c < chans; ++c)
                {
                    auto& st = channels[(size_t) c];
                    double wet = bounce ? (c == 0 ? channels[0].one : c == 1 ? channels[0].two : 0.0) : st.one + st.two;

                    wet = st.lateOversampler.process (wet, [&] (double v) {
                        return s.late ? st.back.process (st.machine.process (v * now.drive, 1.0 / now.drive)) * backGain : Machine::bent (v, s.lineLimit, 12.0);
                    });

                    data[c][i] = (float) (now.dry * st.in + now.wet * st.darkOut.process (st.thinOut.process (st.out.process (wet))));
                }
            }
        }

    private:
        struct Levels
        {
            double lift = 1.0, drive = 1.0, repeats = 0.0, thin = 0.0, dark = 0.0, wet = 0.0, dry = 1.0;

            void slide (const Levels& to, double f)
            {
                for (auto m : { &Levels::lift, &Levels::drive, &Levels::repeats, &Levels::thin, &Levels::dark, &Levels::wet, &Levels::dry })
                    this->*m += (to.*m - this->*m) * f;
            }
        };

        struct Channel
        {
            filter::Oversampler oversampler, lateOversampler;
            Chain front, back, backLoop, way, out;
            Biquad thin, dark, darkWay, thinOut, darkOut;
            Machine machine;
            std::array<AllPass, 4> diffuser;
            Line first, second;
            Wander wander;
            double one = 0.0, two = 0.0, in = 0.0;

            void reset()
            {
                first.reset();
                second.reset();
                oversampler.reset();
                lateOversampler.reset();

                for (auto& a : diffuser)
                    a.reset();

                for (auto* f : { &front, &back, &backLoop, &way, &out })
                    f->reset();

                for (auto* b : { &thin, &dark, &darkWay, &thinOut, &darkOut })
                    b->reset();

                machine.reset();
            }

            static double diffuserMs (const Tuning& t, int c)
            {
                const auto& d = t.diffuserMs[(size_t) (c & 1)];
                return d[0] + d[1] + d[2] + d[3];
            }
        };

        // Room for the latency, the way of the wander and the diffuser
        double shortestMs (const Tuning& t, const Style& s, bool haze) const
        {
            const double blur = haze ? std::max (Channel::diffuserMs (t, 0), Channel::diffuserMs (t, channels.size() > 1 ? 1 : 0)) : 0.0;
            return 1000.0 * (2.0 * filter::Oversampler::latencySamples + Line::shortest) / rate + 0.5 * s.wow.rangeMs - s.wow.offsetMs - t.offsetMs + blur;
        }

        // A machine that stands still reads whole samples: no loss of treble
        double exact (double samples, const Style& s) const
        {
            return s.wow.kind == Wow::none && ! settings.slide ? std::round (samples) : samples;
        }

        void updateTone (const Style& s)
        {
            const auto set = [this] (Biquad Channel::* b, Eq::Kind kind, const Shelf& shelf, double r) {
                for (auto& c : channels)
                    (c.*b).set ({ kind, shelf.hz, shelf.db, 0.7 }, r);
            };

            set (&Channel::thin, Eq::lowShelf, shelfAt (s.thin, now.thin), 2.0 * rate);
            set (&Channel::thinOut, Eq::lowShelf, shelfAt (s.thinOut, now.thin), rate);
            set (&Channel::dark, Eq::highShelf, shelfAt (s.dark, now.dark), 2.0 * rate);
            set (&Channel::darkWay, Eq::highShelf, shelfAt (s.dark, now.dark), rate);
            set (&Channel::darkOut, Eq::highShelf, shelfAt (s.darkOut, now.dark), rate);
        }

        double rate = 44100.0, here = 0.0, from = 0.0, fade = 1.0, swing = 0.0, swingPhase = 0.0;
        int style = -1, untilUpdate = 0;
        bool fresh = true;
        Settings settings;
        Levels now;
        std::vector<Channel> channels;
    };
}
