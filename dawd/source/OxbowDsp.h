#pragma once

// Signal path of the built-in "Oxbow" without engine or JUCE dependencies
// (the plugin in Oxbow.cpp wraps it; an offline harness can run it on raw
// samples): two delay lines, A and B, that work like an early digital delay.
//
//   in -> drive gain -> + feedback -> converter stage -> input filter
//      -> memory, written and read by a clock -> output filter
//      -> level, pan, flip -> blend with the dry input
//      -> converter stage -> voice filter
//
// The clock is the heart of it. The memory holds `Time` as a number of
// samples at 32 kHz. Whatever changes the speed of the clock changes how
// long they take and the pitch of what is already in there:
//   - Stretch 2, 4, 8 divides the clock: the delay gets longer and the band
//     narrower (13 kHz / stretch), as the two filters follow it.
//   - Clock 1..2 speeds it up: shorter and a little brighter.
//   - Wobble adds 0..1 times the basic speed, moved by a wave; each line
//     takes its own share of it, or the opposite of the wave.
// Between two ticks the output holds its value; what the output filter
// leaves of the steps is the grain of the long settings.
//
// Hold stops writing: the memory plays its content in a loop, unchanged.
//
// The converter stage stops just below full scale, with a slight offset
// between the sides, and gets duller with the level. It comes twice, so a
// loud dry signal bends in it too. Drive also turns the output down by a
// third of its dB.
//
// Everything runs at four times the sample rate; the way back from the
// outputs to the inputs takes another 50 microseconds. The numbers were measured on the target sound and
// fitted together over all settings.

#include "FilterCore.h"

#include <vector>

namespace dawd::oxbow
{
    enum class Routing
    {
        shared,    // both outputs feed both inputs
        split,     // each line feeds itself
        diffuse,   // the outputs are mixed by a reflection before they go back, so nothing builds up
        chain,     // A feeds B, each with its own feedback
        crossed,   // A feeds B and B feeds A
        bounce     // only A gets the input, B gets A, A gets B back
    };

    enum class Wave { triangle, square, sine, rampUp, rampDown };

    constexpr double clockRate = 32000.0;
    constexpr double maxTimeMs = 4000.0;

    struct Line
    {
        double timeMs = 250.0;       // at stretch 1 and clock 1
        double feedback = 0.0;       // 0..1.25
        double level = 1.0;          // gain
        double pan = 0.0;            // -1..1
        bool flip = false;
        double wobble = 1.0;         // share of the wobble, below 0: opposite of the wave
    };

    struct Settings
    {
        Line a, b;
        int stretch = 1;             // 1, 2, 4, 8
        double clock = 1.0;          // 1..2
        double driveDb = 0.0;
        Routing routing = Routing::split;
        double wobble = 0.0;         // 0..1
        double wobbleHz = 1.0;
        Wave wave = Wave::triangle;
        bool hold = false;
        double highCutHz = 4289.0, lowCutHz = 0.1;   // one pole each, in the feedback ...
        bool filterOutput = false;                   // ... or also in the output
        double blend = 0.5;          // dry falls as a cosine, the delays rise in a straight line
    };

    struct Tuning
    {
        // converter stage: where it stops on each side and how far before
        // that it starts to bend; then a low pass that closes with the level:
        // share kept per sample at 44.1 kHz = slope * level ^ power, the
        // level follows the signal with these times
        double clipHigh = 0.9396, clipLow = 0.9287, knee = 0.0275;
        double slope = 0.8102, power = 1.778, attackMs = 0.0128, releaseMs = 1.114;
        double trimDb = -0.294;         // of the whole output
        double window = 0.903;           // a tick takes the mean over this part of a basic clock period
        double backSeconds = 51.0e-6;    // way from the output filter back to the inputs
        double glideSeconds = 0.25;      // Time slides to a new value
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    // Poles and zeros of one second-order section (Hz, Q), unity at DC
    struct Section { double poleHz, poleQ, zeroHz, zeroQ; };

    // In front of and behind the memory at stretch 1; divided by the stretch
    constexpr std::array<Section, 4> inputFilter { {
        { 9577.8, 0.3861, 21822.6, 60.9966 }, { 9534.6, 1.4789, 82608.3, 4.5372 }, { 12840.5, 9.4416, 25375.4, 0.6390 }, { 21174.0, 2.0633, 15838.2, 61.7421 } } };
    constexpr std::array<Section, 4> outputFilter { {
        { 5320.4, 0.4179, 20242.7, 0.4946 }, { 12982.7, 9.2842, 71421.3, 0.8937 }, { 10926.3, 2.0560, 21925.7, 47.2532 }, { 46198.1, 0.9717, 15732.9, 61.1875 } } };
    constexpr std::array<Section, 2> voiceFilter { { { 6005.7, 0.6842, 9562.0, 0.5522 }, { 15042.4, 1.7370, 20333.0, 0.9336 } } };
    inline double filterScale (int stretch) { return (stretch == 8 ? 0.974 : stretch == 4 ? 0.9928 : stretch == 2 ? 0.997 : 1.0) * stretch; }

    class Biquad
    {
    public:
        void set (const Section& s, double scale, double rate)
        {
            double n1, n2;
            roots (s.poleHz / scale, s.poleQ, rate, a1, a2);
            roots (s.zeroHz / scale, s.zeroQ, rate, n1, n2);
            b0 = (1.0 + a1 + a2) / (1.0 + n1 + n2);
            b1 = b0 * n1;
            b2 = b0 * n2;
            // delay of low notes: what the poles add minus what the zeros take
            const auto delay = [rate] (double c1, double c2) { return (c1 + 2.0 * c2) / (1.0 + c1 + c2) / rate; };
            delaySeconds = delay (n1, n2) - delay (a1, a2);
        }

        void reset() { z1 = z2 = 0.0; }

        double process (double x)
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }

        double delaySeconds = 0.0;

    private:
        static void roots (double hz, double q, double rate, double& c1, double& c2)
        {
            const double w = 2.0 * filter::pi * hz / rate, r = std::exp (-w / (2.0 * q));
            c1 = -2.0 * r * std::cos (q > 0.5 ? w * std::sqrt (1.0 - 1.0 / (4.0 * q * q)) : 0.0);
            c2 = r * r;
        }

        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0, z1 = 0.0, z2 = 0.0;
    };

    template <size_t count>
    struct Chain
    {
        std::array<Biquad, count> sections;

        // returns the delay of low notes in seconds
        double set (const std::array<Section, count>& design, double scale, double rate)
        {
            double delay = 0.0;

            for (size_t i = 0; i < count; ++i)
            {
                sections[i].set (design[i], scale, rate);
                delay += sections[i].delaySeconds;
            }

            return delay;
        }

        void reset() { for (auto& s : sections) s.reset(); }

        double process (double x)
        {
            for (auto& s : sections)
                x = s.process (x);

            return x;
        }
    };

    // Converter stage: limits, and gets duller with the level
    class Clipper
    {
    public:
        void prepare (double runRate)
        {
            const auto keep = [runRate] (double ms) { return std::exp (-1000.0 / (ms * runRate)); };
            attack = keep (tuning().attackMs);
            release = keep (tuning().releaseMs);
            samplesPerUnit = runRate / 44100.0;
            reset();
        }

        void reset() { level = y = 0.0; }

        double process (double x)
        {
            x = limit (x);
            const double now = std::abs (x);
            level = now + (level - now) * (now > level ? attack : release);

            if (level < 0.01)   // nothing to hear of it; spares the power
                return y = x;

            const double kept = std::min (tuning().slope * std::pow (level, tuning().power), 0.95), time = kept / (1.0 - kept) * samplesPerUnit;
            return y = x + (y - x) * time / (1.0 + time);
        }

    private:
        static double limit (double x)
        {
            const auto& t = tuning();
            const double top = x > 0.0 ? t.clipHigh : t.clipLow, a = std::abs (x), from = top - t.knee;

            if (a <= from)
                return x;

            const double over = std::min ((a - from) / (2.0 * t.knee), 1.0);
            return std::copysign (from + 2.0 * t.knee * (over - 0.5 * over * over), x);
        }

        double attack = 0.0, release = 0.0, samplesPerUnit = 4.0, level = 0.0, y = 0.0;
    };

    // High cut and low cut, one pole each
    class Tone
    {
    public:
        void reset() { low = slow = 0.0; }

        double process (double x, double high, double lowCut)
        {
            low += high * (x - low);
            slow += lowCut * (low - slow);
            return low - slow;
        }

    private:
        double low = 0.0, slow = 0.0;
    };

    // One delay line from the first converter stage to the output filter
    class Memory
    {
    public:
        void prepare (double runRate)
        {
            rate = runRate;
            clipper.prepare (rate);
            store.assign ((size_t) (maxTimeMs * clockRate / 1000.0) + 8, 0.0f);
            reset();
        }

        void reset()
        {
            std::fill (store.begin(), store.end(), 0.0f);
            clipper.reset();
            input.reset();
            output.reset();
            recent = {};
            edges = {};
            held = phase = 0.0;
            length = -1.0;
        }

        void set (int newStretch, double timeMs)
        {
            if (newStretch != stretch)
            {
                stretch = newStretch;
                const double scale = filterScale (stretch);
                pathSeconds = input.set (inputFilter, scale, rate) + output.set (outputFilter, scale, rate) + (readBack + 1.5) / rate;
            }

            // Time is what comes out at clock 1; the filters and half a tick
            // of holding already take a part of it
            goal = std::clamp (std::round ((timeMs / 1000.0 - pathSeconds / stretch) * clockRate - 0.5), 1.0, (double) store.size() - 4.0);

            if (length < 0.0)
                length = goal;
        }

        // speed: clock against the basic one; glide: share of the way to a new Time per sample
        double process (double x, double speed, bool hold, double glide)
        {
            for (size_t i = recent.size() - 1; i > 0; --i)
                recent[i] = recent[i - 1];

            recent[0] = input.process (clipper.process (x));

            if (length != goal)
            {
                length += (goal - length) * glide;

                if (std::abs (goal - length) < 0.02)
                    length = goal;
            }

            const double step = clockRate * speed / stretch / rate, half = 0.5 * tuning().window * rate / (clockRate * speed) / std::sqrt (3.0);

            for (phase += step; phase >= 1.0;)
            {
                phase -= 1.0;
                tick (phase / step, half, hold);
            }

            const double out = held + edges[0];
            edges = { edges[1], edges[2], 0.0 };
            return output.process (out);
        }

    private:
        static constexpr double readBack = 3.0;   // samples of `recent` behind the tick, so the window has both sides

        void tick (double age, double half, bool hold)
        {
            const int size = (int) store.size();
            const double value = recall (length);
            store[(size_t) write] = (float) (hold ? value : 0.5 * (heard (readBack + age - half) + heard (readBack + age + half)));
            write = write + 1 < size ? write + 1 : 0;

            for (size_t i = 0; i < edges.size(); ++i)
                edges[i] += (value - held) * (smoothStep (age + (double) i) - 1.0);

            held = value;
        }

        // A step of the output spread over three samples (a spline), so its
        // edges do not fold back into the audible range
        static double smoothStep (double t)
        {
            if (t < 1.0)
                return t * t * t / 6.0;

            if (t < 2.0)
                return 1.0 / 6.0 + (t - 1.0) * (0.5 + (t - 1.0) * (0.5 - (t - 1.0) / 3.0));

            return 1.0 - (3.0 - t) * (3.0 - t) * (3.0 - t) / 6.0;
        }

        // value written `back` ticks ago
        double recall (double back) const
        {
            const int size = (int) store.size(), whole = (int) back;
            const double part = back - whole;
            int i = write - whole;

            if (i < 0)
                i += size;

            if (part == 0.0)
                return store[(size_t) i];

            return store[(size_t) i] * (1.0 - part) + store[(size_t) (i > 0 ? i - 1 : size - 1)] * part;
        }

        // filtered input `back` samples ago, cubic between the samples
        double heard (double back) const
        {
            const int i = std::clamp ((int) back, 1, (int) recent.size() - 3);
            const double f = back - i, p0 = recent[(size_t) i - 1], p1 = recent[(size_t) i], p2 = recent[(size_t) i + 1], p3 = recent[(size_t) i + 2];
            return p1 + 0.5 * f * (p2 - p0 + f * (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3 + f * (3.0 * (p1 - p2) + p3 - p0)));
        }

        double rate = 176400.0;
        int stretch = 0, write = 0;
        double pathSeconds = 0.0, goal = 1.0, length = -1.0, phase = 0.0, held = 0.0;
        std::vector<float> store;
        std::array<double, 10> recent {};
        std::array<double, 3> edges {};
        Clipper clipper;
        Chain<4> input, output;
    };

    // Wave of the wobble, 0..1, at `turns` (whole turns drop out)
    inline double waveAt (Wave wave, double turns)
    {
        const double p = turns - std::floor (turns);

        switch (wave)
        {
            case Wave::triangle:  return p < 0.5 ? 2.0 * p : 2.0 - 2.0 * p;
            case Wave::square:    return p < 0.5 ? 1.0 : 0.0;
            case Wave::sine:      return 0.5 - 0.5 * std::cos (2.0 * filter::pi * p);
            case Wave::rampUp:    return p;
            case Wave::rampDown:  break;
        }

        return 1.0 - p;
    }

    class Processor
    {
    public:
        // the filters of the two 2x stages (23.25 samples each at their rate)
        static constexpr int latencySamples = filter::Oversampler::latencySamples + (filter::Oversampler::latencySamples + 1) / 2;

        void prepare (double sampleRate, int numChannels)
        {
            rate = 4.0 * sampleRate;
            channels = std::clamp (numChannels, 1, 2);
            memories[0].prepare (rate);
            memories[1].prepare (rate);

            for (auto& c : outClip)
                c.prepare (rate);

            wayBack.assign ((size_t) std::max (1L, std::lround (tuning().backSeconds * rate)), {});

            for (auto& v : voices)
                v.set (voiceFilter, 1.0, rate);

            reset();
        }

        void reset()
        {
            for (auto* set : { &upOuter, &upInner, &downOuter, &downInner })
                for (auto& o : *set)
                    o.reset();

            for (auto& m : memories) m.reset();
            for (auto& c : outClip) c.reset();
            for (auto& t : loopTone) t.reset();
            for (auto& t : outTone) t.reset();
            for (auto& v : voices) v.reset();
            std::fill (wayBack.begin(), wayBack.end(), std::array<double, 2> {});
            wayPos = 0;
            fresh = true;
        }

        void setSettings (const Settings& s) { settings = s; }

        // turns: place in the wobble at the first sample, turnsPerSecond its speed.
        // data: one or two channels; a single one gets the mean of both sides
        void process (float* const* data, int numChannels, int numSamples, double turns, double turnsPerSecond)
        {
            const auto& s = settings;
            const int chans = std::min (numChannels, channels);

            if (chans < 1)
                return;

            for (int i = 0; i < 2; ++i)
                memories[(size_t) i].set (s.stretch, (i == 0 ? s.a : s.b).timeMs);

            const Gains goal = gainsFor (s);

            if (fresh)
                now = goal;

            fresh = false;
            const double ease = 1.0 - std::exp (-1.0 / (0.005 * rate)), glide = 1.0 - std::exp (-1.0 / (tuning().glideSeconds * rate)), turn = turnsPerSecond / rate;

            for (int n = 0; n < numSamples; ++n)
            {
                const double in[2] = { data[0][n], chans > 1 ? data[1][n] : data[0][n] };
                std::array<double, 4> up[2], down[2];

                for (size_t c = 0; c < 2; ++c)
                    upsample (c, in[c], up[c]);

                for (size_t k = 0; k < 4; ++k)
                {
                    now.ease (goal, ease);
                    double l = up[0][k], r = up[1][k];
                    run (l, r, turns, glide);
                    turns += turn;
                    down[0][k] = l;
                    down[1][k] = r;
                }

                double out[2];

                for (size_t c = 0; c < 2; ++c)
                    out[c] = downsample (c, down[c]);

                if (chans > 1)
                {
                    data[0][n] = (float) out[0];
                    data[1][n] = (float) out[1];
                }
                else
                {
                    data[0][n] = (float) (0.5 * (out[0] + out[1]));
                }
            }
        }

    private:
        struct Gains
        {
            std::array<double, 20> v {};

            void ease (const Gains& to, double k)
            {
                for (size_t i = 0; i < v.size(); ++i)
                    v[i] += (to.v[i] - v[i]) * k;
            }
        };

        // Places in Gains
        enum { drive, after, dry, aLeft, aRight, bLeft, bRight, inA, inB, rightToA, aa, ab, ba, bb, high, low, outFilter, clock, wobbleA, wobbleB };

        Gains gainsFor (const Settings& s)
        {
            Gains g;
            auto& v = g.v;
            v[drive] = filter::dbToGain (s.driveDb);
            v[after] = filter::dbToGain (-s.driveDb / 3.0);
            const double wet = s.blend;
            trim = filter::dbToGain (tuning().trimDb);
            v[dry] = std::cos (0.5 * filter::pi * s.blend);

            const auto pan = [&] (const Line& l, size_t left, size_t right) {
                const double angle = 0.25 * filter::pi * (1.0 + std::clamp (l.pan, -1.0, 1.0)), gain = wet * l.level * v[after] * (l.flip ? -1.0 : 1.0);
                v[left] = gain * std::cos (angle);
                v[right] = gain * std::sin (angle);
            };

            pan (s.a, aLeft, aRight);
            pan (s.b, bLeft, bRight);
            v[inA] = v[inB] = 1.0;
            const double a = s.a.feedback, b = s.b.feedback;

            // ab: from A to the input of B
            switch (s.routing)
            {
                case Routing::shared:   v[aa] = v[ab] = a; v[ba] = v[bb] = b; break;
                case Routing::split:    v[aa] = a; v[bb] = b; break;
                case Routing::diffuse:  v[aa] = 0.8 * a; v[ab] = v[ba] = 0.6 * a; v[bb] = -0.8 * a; break;
                case Routing::crossed:  v[ab] = a; v[ba] = b; break;
                case Routing::chain:    v[aa] = a; v[bb] = b; v[ab] = 1.0; break;
                case Routing::bounce:   v[ba] = a; v[ab] = 1.0; break;
            }

            if (s.routing == Routing::chain || s.routing == Routing::bounce)   // both sides go into A
            {
                v[inA] = v[rightToA] = 0.5;
                v[inB] = 0.0;
            }

            v[high] = 1.0 - std::exp (-2.0 * filter::pi * std::min (s.highCutHz, 0.45 * rate) / rate);
            v[low] = 1.0 - std::exp (-2.0 * filter::pi * s.lowCutHz / rate);
            v[outFilter] = s.filterOutput ? 1.0 : 0.0;
            v[clock] = std::clamp (s.clock, 1.0, 2.0);
            v[wobbleA] = s.wobble * s.a.wobble;
            v[wobbleB] = s.wobble * s.b.wobble;
            return g;
        }

        // One sample at four times the rate
        void run (double& l, double& r, double turns, double glide)
        {
            const auto& v = now.v;
            const double wave = waveAt (settings.wave, turns);
            auto& [backA, backB] = wayBack[(size_t) wayPos];
            const double fromA = loopTone[0].process (backA, v[high], v[low]), fromB = loopTone[1].process (backB, v[high], v[low]);
            // Chain and Bounce pass A on as it is, only what goes back is filtered
            const bool direct = settings.routing == Routing::chain || settings.routing == Routing::bounce;
            const double toA = v[drive] * (v[inA] * l + v[rightToA] * r) + v[aa] * fromA + v[ba] * fromB;
            const double toB = v[drive] * v[inB] * r + v[ab] * (direct ? backA : fromA) + v[bb] * fromB;

            const auto speed = [&] (double share) { return v[clock] + std::abs (share) * (share < 0.0 ? 1.0 - wave : wave); };
            const double a = memories[0].process (toA, speed (v[wobbleA]), settings.hold, glide);
            const double b = memories[1].process (toB, speed (v[wobbleB]), settings.hold, glide);
            wayBack[(size_t) wayPos] = { a, b };
            wayPos = wayPos + 1 < (int) wayBack.size() ? wayPos + 1 : 0;
            const double fa = outTone[0].process (a, v[high], v[low]), fb = outTone[1].process (b, v[high], v[low]);
            const double wetA = a + v[outFilter] * (fa - a), wetB = b + v[outFilter] * (fb - b);

            l = voices[0].process (trim * outClip[0].process (v[dry] * l + v[aLeft] * wetA + v[bLeft] * wetB));
            r = voices[1].process (trim * outClip[1].process (v[dry] * r + v[aRight] * wetA + v[bRight] * wetB));
        }

        // The lines of both sides feed each other, so all of them have to be up
        // before the loop runs. An Oversampler does up and down in one go:
        // one set of them only goes up here, the other only down.
        void upsample (size_t c, double x, std::array<double, 4>& to)
        {
            size_t k = 0;
            upOuter[c].process (x, [&] (double half) { return upInner[c].process (half, [&] (double q) { to[k++] = q; return 0.0; }); });
        }

        double downsample (size_t c, const std::array<double, 4>& from)
        {
            size_t k = 0;
            return downOuter[c].process (0.0, [&] (double) { return downInner[c].process (0.0, [&] (double) { return from[k++]; }); });
        }

        double rate = 176400.0;
        int channels = 2, wayPos = 0;
        bool fresh = true;
        double trim = 1.0;
        Settings settings;
        Gains now;
        std::array<filter::Oversampler, 2> upOuter, upInner, downOuter, downInner;
        std::array<Memory, 2> memories;
        std::vector<std::array<double, 2>> wayBack;   // outputs of A and B on their way to the inputs
        std::array<Clipper, 2> outClip;
        std::array<Tone, 2> loopTone, outTone;
        std::array<Chain<2>, 2> voices;
    };
}
