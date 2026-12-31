#pragma once

// Signal path of the built-in "Stairwell" (echo whose repeats climb or fall)
// without engine or JUCE dependencies (the plugin in Stairwell.cpp wraps it).
//
//   in (both sides summed) ─ + ─ bass cut ─ treble cut ─┬─ shift by Step ─── delay ─┬─ wet left
//                            │                          └─ shift, right ───── delay ─┼─ wet right
//                            └──────────────── regen x soft limit ─── left ──────────┘
//
// The shift moves every partial by the same number of Hz (not by an
// interval): two chains of all-pass filters give two copies of the signal a
// quarter turn apart, and mixing them with a turning sine and cosine leaves
// one side band. It sits inside the loop, so every repeat moves one Step
// further. There is one loop, fed by the left side. With opposite sides the
// right one is turned backwards: its repeats walk the same way, always two
// Steps behind the left ones.
//
// The way to the wet output is linear at every level; only the way back
// limits (tanh). Its small signal gain is 1.5 x Regen, so from about 67 % the
// loop sings by itself, at a level the limiter holds. A noise at -120 dBFS
// starts it. The delay time glides like a tape machine: a new Time bends the
// pitch of what is in the loop.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace dawd::stairwell
{
    constexpr double maxDelaySeconds = 16.0;     // 2/1 at 30 BPM
    constexpr double glideSeconds = 0.2268;      // time constant of a new delay time
    constexpr double smoothSeconds = 0.008;      // time constant of the other knobs
    constexpr double loopDrive = 3.0;            // way back: loopCeiling x tanh (loopDrive x out) x regen
    constexpr double loopCeiling = 0.5;
    constexpr double breath = 1.7e-6;            // peak of the noise that starts the loop

    // Corners (Hz) of the two all-pass chains, a well-known design for a
    // quarter turn between them from about 15 Hz to 20 kHz
    constexpr std::array<double, 6> cornersA { 9.0225, 68.53, 278.9325, 1118.9525, 4490.605, 19961.445 };
    constexpr std::array<double, 6> cornersB { 31.31, 139.1775, 558.5575, 2240.6775, 9119.785, 69252.785 };

    struct Settings
    {
        double stepHz = 0;                       // shift per repeat, both directions
        double delaySeconds = 0.3;
        double regen = 0.5;                      // 0..1
        double bassCutHz = 200, trebleCutHz = 5000;
        bool opposite = true;                    // the right side shifts the other way
        double blend = 0.5;                      // 0 dry .. 1 wet, linear
    };

    // Pole of a one-pole filter at this corner
    inline double poleAt (double hz, double rate)
    {
        const double g = 3.14159265358979323846 * hz / rate;
        return (1.0 - g) / (1.0 + g);
    }

    struct AllPassChain
    {
        std::array<double, 6> pole {}, in {}, out {};

        void prepare (const std::array<double, 6>& corners, double rate)
        {
            for (size_t i = 0; i < pole.size(); ++i)
                pole[i] = poleAt (corners[i], rate);
        }

        void reset()  { in = {}; out = {}; }

        double process (double x)
        {
            for (size_t i = 0; i < pole.size(); ++i)
            {
                const double y = in[i] + pole[i] * (out[i] - x);
                in[i] = x;
                out[i] = y;
                x = y;
            }

            return x;
        }
    };

    // One side: memory of the shifted signal, read between two samples
    struct Line
    {
        std::vector<float> memory;

        double process (double x, size_t write, size_t whole, double part)
        {
            const size_t mask = memory.size() - 1;
            memory[write] = (float) x;
            return memory[(write - whole) & mask] * (1.0 - part) + memory[(write - whole - 1) & mask] * part;
        }
    };

    class Processor
    {
    public:
        void prepare (double newRate)
        {
            rate = newRate;
            size_t size = 1;

            while (size < (size_t) (rate * maxDelaySeconds) + 4)
                size *= 2;

            for (auto& l : lines)
                l.memory.assign (size, 0.0f);

            chainA.prepare (cornersA, rate);
            chainB.prepare (cornersB, rate);

            glide = 1.0 - std::exp (-1.0 / (glideSeconds * rate));
            smooth = 1.0 - std::exp (-1.0 / (smoothSeconds * rate));
            reset();
        }

        // Empty loop; the knobs start where they stand, without a glide
        void reset()
        {
            for (auto& l : lines)
                std::fill (l.memory.begin(), l.memory.end(), 0.0f);

            chainA.reset();
            chainB.reset();
            bassIn = bassOut = treble = back = 0;
            write = 0;
            phase = 0;
            seed = 1;
            fresh = true;
        }

        void setSettings (const Settings& s)
        {
            target.delay = std::clamp (s.delaySeconds, 0.0, maxDelaySeconds) * rate;
            target.step = s.stepHz / rate;
            target.regen = std::clamp (s.regen, 0.0, 1.0);
            target.bass = poleAt (s.bassCutHz, rate);
            target.treble = poleAt (s.trebleCutHz, rate);
            target.blend = std::clamp (s.blend, 0.0, 1.0);
            target.right = s.opposite ? -1.0 : 1.0;

            if (fresh)
            {
                now = target;
                fresh = false;
            }
        }

        void process (float* const* io, int channels, int samples)
        {
            constexpr double turn = 6.283185307179586;
            const size_t mask = lines[0].memory.size() - 1;

            for (int i = 0; i < samples; ++i)
            {
                now.delay += glide * (target.delay - now.delay);
                now.step += smooth * (target.step - now.step);
                now.regen += smooth * (target.regen - now.regen);
                now.bass += smooth * (target.bass - now.bass);
                now.treble += smooth * (target.treble - now.treble);
                now.blend += smooth * (target.blend - now.blend);
                now.right += smooth * (target.right - now.right);

                phase += now.step;
                phase -= std::floor (phase);
                const double cosine = std::cos (turn * phase), sine = std::sin (turn * phase);

                seed = seed * 1664525u + 1013904223u;
                const double noise = breath * ((double) seed / 2147483648.0 - 1.0);
                const double left = io[0][i], right = channels > 1 ? io[1][i] : left;
                const double x = 0.5 * (left + right) + noise + back;

                bassOut = x - bassIn + now.bass * bassOut;
                bassIn = x;
                treble = (1.0 - std::abs (now.treble)) * bassOut + now.treble * treble;   // never above unity gain

                const double a = chainA.process (treble) * cosine, b = chainB.process (treble) * sine;
                const double samplesBack = std::floor (now.delay), part = now.delay - samplesBack;
                const size_t whole = (size_t) samplesBack;

                const double wetLeft = lines[0].process (a + b, write, whole, part);
                const double wetRight = lines[1].process (a + b * now.right, write, whole, part);
                back = now.regen * loopCeiling * std::tanh (loopDrive * wetLeft);

                io[0][i] = (float) (left + now.blend * (wetLeft - left));

                if (channels > 1)
                    io[1][i] = (float) (right + now.blend * (wetRight - right));

                write = (write + 1) & mask;
            }
        }

    private:
        // The knobs as the loop uses them: delay in samples, step in turns per sample, cuts as poles
        struct Values { double delay = 0, step = 0, regen = 0, bass = 0, treble = 0, blend = 0, right = 1; };

        double rate = 44100, glide = 0, smooth = 0, phase = 0;
        double bassIn = 0, bassOut = 0, treble = 0, back = 0;
        AllPassChain chainA, chainB;
        std::array<Line, 2> lines;
        size_t write = 0;
        uint32_t seed = 1;
        Values now, target;
        bool fresh = true;
    };
}
