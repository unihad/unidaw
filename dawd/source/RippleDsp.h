#pragma once

// Signal path of the built-in "Ripple" (tremolo) without engine or JUCE
// dependencies (the plugin in Ripple.cpp wraps it; an offline harness can
// run it on raw samples).
//
//   in -> level -> gain of the pattern -> 4x up -> clipper at full scale
//      -> 4x down (soft top end) -> out
//   in -> peak per control block -> detector (threshold, rise, fall)
//      -> rate and depth
//
// The audio waits one control block (32 samples at 44.1 kHz), so the
// detector already knows the block whose gain it sets.
//
// The pattern counts in steps, one pulse each; its position comes from the
// song, so a render always sounds the same. Order per step position:
// Spread (the right side runs ahead), Swing (first step of each pair
// longer or shorter), Shift (each step later or earlier by its own length), then
// Accent by the number of the step in its group of four. The gain of one
// step follows the chosen shape: a few points joined by half cosines or
// straight lines (Tuning). The pattern lags the song by a fixed time, the
// same at every rate.
//
// The detector opens above the threshold: "level" rises with the peak of
// the input, "gate" is open or closed; both end at 1 and then run through
// Rise and Fall. It moves the rate in a straight line up to the factor
// 2^rateFollow (octaves) and scales the depth.
// With a changed rate the pattern position has no fixed place in the song:
// the phase runs on at the new rate and slides back to
// `song position * rate factor` (folded to 8 steps) with lockSeconds — but
// not while the detector falls (Fall), until it is within lockSettle of
// where it goes.

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

namespace dawd::ripple
{
    constexpr double pi = 3.14159265358979323846;

    // Settings of the knobs
    struct Settings
    {
        double depth = 0.5;        // 0..1
        double swing = 0.0;        // -1..1: first step of a pair 0.75..1.25 steps long
        double accentDb = 0.0;     // -20..20: below 0 the first of four steps is quieter, above 0 the other three
        double spread = 0.0;       // 0..1: the right side runs ahead by up to half a step
        double shift = 0.0;        // -0.5..0.5 steps, above 0 = later
        double rateFollow = 0.0;   // octaves with the detector fully open
        double depthFollow = 0.0;  // -1..1: above 0 the depth opens with the detector, below 0 it closes
        double threshDb = -40.0;   // dBFS, peak
        double riseMs = 500.0, fallMs = 500.0;   // time to about 98 %
        bool gate = false;
        double levelDb = 0.0;
        int shape = 0;             // index into Tuning::shapes
    };

    struct CurvePoint { double at, gain; };

    // Gain over one step: points in order from 0 to 1 (two at the same
    // place = a jump), joined by half cosines or straight lines. After its
    // last point a step joins the next one: at `join` (at in the next step,
    // with that one's accent) or else at the first point of the next step.
    struct Shape
    {
        bool straight;
        std::vector<CurvePoint> points;
        std::optional<CurvePoint> join {};
    };

    // Every measured or fitted number in one place
    struct Tuning
    {
        // the shapes in the order of the Shape knob (names in Ripple.cpp)
        std::vector<Shape> shapes {
            { false, { { 0.03, 0.02 }, { 0.3, 0.96 }, { 0.4, 1.0 }, { 0.45, 0.99 }, { 0.55, 0.93 }, { 0.8, 0.02 }, { 0.85, 0.04 } }, CurvePoint { 0.0, 0.02 } },
            { false, { { 0.0, 0.0 }, { 0.5, 1.0 } } },                                     // sine
            { true,  { { 0.0, 0.0 }, { 0.5, 1.0 } } },                                     // triangle
            { true,  { { 0.0, 0.0 }, { 1.0, 1.0 } } },                                     // ramp up
            { true,  { { 0.0, 1.0 }, { 1.0, 0.0 } } },                                     // ramp down
            { true,  { { 0.0, 0.0 }, { 0.875, 1.0 } } },                                   // saw up
            { true,  { { 0.125, 1.0 }, { 1.0, 0.0 } } },                                   // saw down
            { true,  { { 0.0, 0.0 }, { 0.0, 1.0 }, { 0.5, 1.0 }, { 0.5, 0.0 } } },        // square
            { false, { { 0.0, 0.0 }, { 0.1, 1.0 }, { 0.5, 1.0 }, { 0.6, 0.0 } } },        // round square
            { true,  { { 0.0, 0.0 }, { 0.25, 1.0 }, { 0.5, 1.0 }, { 0.75, 0.0 } } },      // trapezoid
            { false, { { 0.0, 0.0 }, { 0.125, 1.0 }, { 0.25, 1.0 }, { 0.375, 0.0 } } } }; // short pulse
        double levelSlope = 4.0;      // detector "level" per peak above the threshold (full scale = 1)
        double gateSlope = 256.0;     // "gate": the same, practically a switch
        double timeFactor = 0.25;     // time constant / displayed time
        double lockSeconds = 2.5;
        double lockSettle = 2e-6;     // the slide waits while the detector falls and is further than this from where it goes
        double leadSeconds = -0.00215; // the pattern runs this far ahead of the audio (below 0: behind it)
        double clipHard = 78.0;       // hardness of the clipper knee
        double upHz = 0.47, downHz = 0.474;   // corners of the oversampling filters / sample rate
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }

    // Gain of one step at u with its accent: its points, then the way to the
    // point where it joins the next step (`join`, at joinAt in u of this
    // step, so Swing and Shift move it), with the accent of that one
    inline double curveAt (const Shape& shape, double u, double accent, double nextAccent, const CurvePoint& join, double joinAt)
    {
        const auto& c = shape.points;
        size_t i = 0;

        while (i + 1 < c.size() && u >= c[i + 1].at)
            ++i;

        const CurvePoint a { c[i].at, c[i].gain * accent };
        const CurvePoint b = i + 1 < c.size() ? CurvePoint { c[i + 1].at, c[i + 1].gain * accent } : CurvePoint { joinAt, join.gain * nextAccent };
        const double x = std::clamp ((u - a.at) / std::max (1e-9, b.at - a.at), 0.0, 1.0);
        return a.gain + (b.gain - a.gain) * (shape.straight ? x : 0.5 - 0.5 * std::cos (pi * x));
    }

    // Gain of the pattern at a position in steps (one side, depth already scaled)
    inline double patternGain (const Tuning& t, const Settings& s, double steps, double depth)
    {
        const auto& shape = t.shapes[(size_t) std::clamp (s.shape, 0, (int) t.shapes.size() - 1)];
        const auto& c = shape.points;
        const CurvePoint join = shape.join.value_or (c.front());

        // swing: within each pair of steps the first one is `first` long,
        // the second one the rest; shift moves every step by its own length
        const double first = 1.0 + 0.25 * std::clamp (s.swing, -1.0, 1.0);
        const double x = steps;
        auto stepAt = [&] (double number, double& start) {
            const double pair = std::floor (number / 2.0);
            const bool second = number - 2.0 * pair > 0.5;
            const double length = second ? 2.0 - first : first;
            start = 2.0 * pair + (second ? first : 0.0) + s.shift * length;
            return length;
        };

        // the last step that has begun (a shifted step may begin before or
        // after its unshifted place); before its first point, and where it
        // begins early, the one before keeps sounding until its last segment
        const double pair = std::floor (x / 2.0), in = x - 2.0 * pair;
        double step = 2.0 * pair + (in < first ? 0.0 : 1.0) + 1.0, start = 0.0;

        while (step > 2.0 * pair - 2.0)
        {
            stepAt (step, start);

            if (start <= x)
                break;

            step -= 1.0;
        }

        double previous = 0.0, next = 0.0;
        const double previousLength = stepAt (step - 1.0, previous), length0 = stepAt (step, start);

        if ((x - previous) / previousLength < c.back().at || (x - start) / length0 < c.front().at)
            step -= 1.0;

        const double length = stepAt (step, start), nextLength = stepAt (step + 1.0, next);
        const double u = (x - start) / length;
        const double joinAt = (next - start + join.at * nextLength) / length;
        auto accent = [&s] (double number) {
            const bool one = number - 4.0 * std::floor (number / 4.0) < 0.5;
            return (one ? s.accentDb < 0.0 : s.accentDb > 0.0) ? dbToGain (-std::abs (s.accentDb)) : 1.0;
        };
        return 1.0 - depth * (1.0 - curveAt (shape, u, accent (step), accent (step + 1.0), join, joinAt));
    }

    // Clipper at full scale with a narrow knee
    inline double clip (const Tuning& t, double u)
    {
        const double a = std::abs (u);
        return a < 0.8 ? u : u / std::pow (1.0 + std::pow (a, t.clipHard), 1.0 / t.clipHard);
    }

    // Position of the song for the block that process() gets
    struct Position
    {
        double steps = 0.0;            // at the first sample
        double stepsPerSecond = 4.0;
        bool running = true;           // false: the song stands, the pattern runs on by itself
    };

    class Processor
    {
    public:
        static constexpr int os = 4, phaseTaps = 32, taps = os * phaseTaps;

        static int controlSamples (double sampleRate) { return std::max (1, (int) std::lround (32.0 * sampleRate / 44100.0)); }

        // Delay of the control block and the two oversampling filters (samples)
        static int latencySamples (double sampleRate) { return controlSamples (sampleRate) + phaseTaps; }

        void prepare (double sampleRate, int numChannels)
        {
            rate = sampleRate;
            control = controlSamples (rate);
            channels.assign ((size_t) std::max (0, numChannels), {});
            upFir = lowPass (tuning().upHz / os, (double) os);
            downFir = lowPass (tuning().downHz / os, 1.0);
            reset();
        }

        void reset()
        {
            for (auto& c : channels)
            {
                c = {};
                c.wait.assign ((size_t) control, 0.0);
            }

            env = 0.0;
            peak = 0.0;
            fill = 0;
            fresh = true;
        }

        void setSettings (const Settings& s) { settings = s; }

        // The offset of the phase at the start in steps (only for comparisons with a measurement)
        void setStartOffset (double steps) { startOffset = steps; }

        void process (float* const* data, int numChannels, int numSamples, const Position& pos)
        {
            const auto& t = tuning();
            const int chans = std::min (numChannels, (int) channels.size());
            const double perSample = pos.stepsPerSecond / rate;
            lead = pos.stepsPerSecond * (t.leadSeconds - control / rate);

            if (pos.running)
            {
                // start, seek, loop: take the place of the song at once
                if (fresh || ! wasRunning || std::abs (pos.steps - song) > 0.01)
                    phase = pos.steps * rateFactor() + (fresh ? startOffset : 0.0);

                song = pos.steps;
            }
            else if (fresh)
            {
                song = phase = 0.0;
            }

            wasRunning = pos.running;

            if (fresh)
            {
                for (int c = 0; c < chans; ++c)
                    channels[(size_t) c].gain = channels[(size_t) c].next = gainOf (c);

                fresh = false;
            }

            const double level = dbToGain (settings.levelDb);

            for (int i = 0; i < numSamples; ++i)
            {
                if (fill == 0)
                    advance (control * perSample);

                const double mix = (double) (fill + 1) / control;

                for (int c = 0; c < chans; ++c)
                {
                    auto& st = channels[(size_t) c];
                    peak = std::max (peak, (double) std::abs (data[c][i]));
                    const double x = std::exchange (st.wait[(size_t) fill], (double) data[c][i]);
                    data[c][i] = (float) oversampledClip (t, st, x * level * (st.gain + (st.next - st.gain) * mix));
                }

                song += perSample;

                if (++fill == control)
                    fill = 0;
            }
        }

    private:
        struct Channel
        {
            double gain = 1.0, next = 1.0;
            std::vector<double> wait;
            std::array<double, (size_t) phaseTaps> up {};
            std::array<double, (size_t) taps> down {};
            int upPos = 0, downPos = 0;
        };

        // the rate moves in a straight line from 1 to 2^rateFollow as the detector opens
        double rateFactor() const { return 1.0 + (std::exp2 (settings.rateFollow) - 1.0) * env; }

        double gainOf (int channel) const
        {
            const double f = settings.depthFollow;
            const double depth = settings.depth * (f >= 0.0 ? 1.0 - f * (1.0 - env) : 1.0 + f * env);
            return patternGain (tuning(), settings, phase + lead + (channel == 1 ? 0.5 * settings.spread : 0.0), depth);
        }

        // One control block on: detector from the peak of the last block,
        // phase and gains for the end of the next one
        void advance (double steps)
        {
            const auto& t = tuning();
            const double over = peak - dbToGain (settings.threshDb);
            const double open = std::clamp ((settings.gate ? t.gateSlope : t.levelSlope) * over, 0.0, 1.0);
            const double tau = std::max (1e-5, (open > env ? settings.riseMs : settings.fallMs) * 0.001 * t.timeFactor);
            const double seconds = control / rate;
            env += (open - env) * (1.0 - std::exp (-seconds / tau));
            peak = 0.0;
            const bool falling = open < env - t.lockSettle;

            const double factor = rateFactor();

            if (! wasRunning)
                phase += steps * factor;
            else if (settings.rateFollow == 0.0)
                phase = song + steps;
            else if (falling)
                phase += steps * factor;
            else
            {
                const double off = std::remainder (song * factor - phase, 8.0);
                phase += steps * factor + off * (1.0 - std::exp (-seconds / std::max (0.01, t.lockSeconds)));
            }

            for (int c = 0; c < (int) channels.size(); ++c)
            {
                auto& st = channels[(size_t) c];
                st.gain = st.next;
                st.next = gainOf (c);
            }
        }

        double oversampledClip (const Tuning& t, Channel& st, double x) const
        {
            st.up[(size_t) st.upPos] = x;

            for (int p = 0; p < os; ++p)
            {
                double u = 0.0;

                for (int k = 0; k < phaseTaps; ++k)
                    u += upFir[(size_t) (p + k * os)] * st.up[(size_t) ((st.upPos - k) & (phaseTaps - 1))];

                st.down[(size_t) st.downPos] = clip (t, u);
                st.downPos = (st.downPos + 1) & (taps - 1);
            }

            st.upPos = (st.upPos + 1) & (phaseTaps - 1);

            double y = 0.0;

            for (int k = 0; k < taps; ++k)
                y += downFir[(size_t) k] * st.down[(size_t) ((st.downPos - 1 - k) & (taps - 1))];

            return y;
        }

        // Windowed sinc (Blackman-Harris), centre at taps / 2: whole samples of delay
        static std::array<double, (size_t) taps> lowPass (double corner, double gain)
        {
            std::array<double, (size_t) taps> h {};
            double sum = 0.0;

            for (int i = 0; i < taps; ++i)
            {
                const double x = i - taps / 2, w = 2 * pi * i / taps;
                const double win = 0.35875 - 0.48829 * std::cos (w) + 0.14128 * std::cos (2 * w) - 0.01168 * std::cos (3 * w);
                h[(size_t) i] = win * (x == 0 ? 2 * corner : std::sin (2 * pi * corner * x) / (pi * x));
                sum += h[(size_t) i];
            }

            for (auto& v : h)
                v *= gain / sum;

            return h;
        }

        double rate = 44100.0;
        int control = 32, fill = 0;
        Settings settings;
        double env = 0.0, peak = 0.0, phase = 0.0, song = 0.0, lead = 0.0, startOffset = 0.0;
        bool fresh = true, wasRunning = false;
        std::array<double, (size_t) taps> upFir {}, downFir {};
        std::vector<Channel> channels;
    };
}
