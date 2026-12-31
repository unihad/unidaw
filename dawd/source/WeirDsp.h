#pragma once

// "Weir", two plain high passes for the modular synth, without engine or JUCE
// code. Both have one pole (6 dB per octave) and no limit of any kind: they
// sound the same at every level. One voice, one channel.
//
//   Sweep  one knob, the corner in Hz. Meant for the place before the main
//          filter; run it at the doubled sample rate of the voice.
//   Step   one switch with five positions, for the place behind it: Open only
//          takes away what is too low to hear, Low, Mid and High thin the bass
//          out more and more, Lift is the other way round and raises it.
//
// A digital one-pole filter falls short of its curve near the top of the
// band. Sweep therefore takes its two numbers, corner and level, from where
// the curve should be in the lows and at 16 kHz: the sound is the same at
// any sample rate. The numbers of the sound sit in Tuning.

#include <algorithm>
#include <array>
#include <cmath>

namespace dawd::weir
{
    enum class Position { lift, open, low, mid, high };

    struct Tuning
    {
        static constexpr double lowestHz = 5.0, highestHz = 23700.0;   // corner of Sweep
        static constexpr double level = 0.01774;       // of Sweep, as an exponent (0.15 dB)
        // Sweep near the top, times the square of the corner / 10 kHz: the
        // lows a little lower, 16 kHz a little louder (exponents)
        static constexpr double lowsDown = 0.00385, topUp = 0.09972;
        static constexpr double topHz = 16000.0;
        static constexpr double topRoom = 0.1;         // keeps what lies above the audible band from growing

        struct Shape { double hz, high, low; };        // corner, level above and below it

        static constexpr std::array<Shape, 5> positions { {
            { 61.02, 0.9355, 2.4170 },
            { 10.00, 1.0, 0.0 },
            { 61.76, 1.0, 0.0 },
            { 127.26, 1.0, 0.0 },
            { 297.11, 1.0, 0.0 } } };
    };

    // One pole (trapezoidal rule): high * what is above the corner + low * what is below
    class OnePole
    {
    public:
        void reset()
        {
            state = 0.0;
            left = 0;
            fresh = true;
        }

        // g = tan (pi * corner / rate). Slides there within `steps` calls of process()
        void set (double g, double high, double low, int steps)
        {
            goal = { g / (1.0 + g), high, low };
            left = fresh ? 0 : std::max (0, steps);
            fresh = false;

            if (left == 0)
                now = goal;
            else
                for (size_t i = 0; i < now.size(); ++i)
                    move[i] = (goal[i] - now[i]) / left;
        }

        double process (double x)
        {
            if (left > 0)
            {
                if (--left == 0)
                    now = goal;
                else
                    for (size_t i = 0; i < now.size(); ++i)
                        now[i] += move[i];
            }

            const double v = (x - state) * now[0], below = state + v;
            state = below + v;
            return now[1] * (x - below) + now[2] * below;
        }

    private:
        std::array<double, 3> now {}, goal {}, move {};   // share of the corner, high, low
        double state = 0.0;
        int left = 0;
        bool fresh = true;
    };

    inline constexpr double pi = 3.14159265358979323846;

    class Sweep
    {
    public:
        void prepare (double sampleRate)
        {
            rate = sampleRate;
            top = std::tan (pi * std::min (Tuning::topHz / rate, 0.45));
            reset();
        }

        void reset() { filter.reset(); }

        // Once per block of `steps` calls of process()
        void set (double hz, int steps)
        {
            hz = std::clamp (hz, Tuning::lowestHz, Tuning::highestHz);
            const double u = hz * hz * 1.0e-8, r = hz / Tuning::topHz;
            // the curve: slope in the lows (per tan), level at topHz
            const double slope = std::exp (Tuning::level - Tuning::lowsDown * u) * rate / (pi * hz) * top;
            const double level = std::exp (Tuning::level + Tuning::topUp * u) / std::sqrt (1.0 + r * r);
            const double g = top * level / std::sqrt (std::max (slope * slope - level * level, Tuning::topRoom * level * level));
            filter.set (g, slope / top * g, 0.0, steps);
        }

        double process (double x) { return filter.process (x); }

    private:
        OnePole filter;
        double rate = 88200.0, top = 0.64;
    };

    class Step
    {
    public:
        void prepare (double sampleRate)
        {
            rate = sampleRate;
            reset();
        }

        void reset() { filter.reset(); }

        // Slides to the position within `steps` calls of process()
        void set (Position position, int steps)
        {
            const auto& p = Tuning::positions[(size_t) position];
            filter.set (std::tan (pi * p.hz / rate), p.high, p.low, steps);
        }

        double process (double x) { return filter.process (x); }

    private:
        OnePole filter;
        double rate = 88200.0;
    };
}
