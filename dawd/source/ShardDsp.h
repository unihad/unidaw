#pragma once

// Signal path of the built-in "Shard" without engine or JUCE dependencies
// (the plugin in Shard.cpp wraps it; an offline harness can run it on raw
// samples): a delay that plays the input back in grains, shifted in pitch,
// forwards or backwards, and feeds them back into itself.
//
//   in -> input gain -> + feedback -> memory (one per side)
//      -> two read heads that take turns (grains) -> high cut -> low cut -> tone
//      -> duck -> output gain -> clip -> blend with the dry input
//      (Input and Output act on the wet side only; the dry input passes untouched)
//
// Each side has one memory and a read head that moves through it at the
// speed of its pitch (backwards when Reverse is on). Because the head moves
// at another speed than the writing, its delay grows or shrinks; after one
// grain a second head takes over at the start again and the two fade into
// each other over Smooth (at most half a grain).
//   - Free: the delay of a head sweeps the range Delay .. Delay + Grain, a
//     grain lasts Grain / |1 - speed|. Without a pitch shift (forwards) the
//     head rests in the middle of the range. The first grain starts half way.
//   - Synced: a grain starts on every note of Grain in the song; its delay
//     starts at Delay (pitched down or reversed) or Delay + Smooth (pitch 0)
//     and moves on at 1 - speed; pitched up it ends at Delay + Smooth.
// Heads read between the samples on a straight line (pitched down, images
// reach into the treble, as on the target sound); the wet output comes a
// little later than the feedback (Tuning).
// The right side can have a shorter Grain and Delay (Grain Skew, Delay
// Skew); Spread lowers the left side by its cents and raises the right side
// by as much.
//
// The feedback takes the filtered grains back into the memories: turned by
// 45 degrees between the sides, each side apart, or bouncing (the left side
// hears the left input and the right side, the right side hears only the
// left grains). So every repeat is shifted and filtered once more.
//
// Duck follows the peaks of the input: positive values turn the grains down
// while the input is above Threshold, negative ones while it is below
// (a gate). It moves in dB, the full depth within Attack or Release.
//
// The numbers were measured on the target sound; see Tuning.

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace dawd::shard
{
    enum class Routing { turn, apart, bounce };
    enum class DuckTarget { output, regen, both };

    constexpr double maxGrainMs = 4000.0;
    constexpr double maxDelayMs = 4000.0;
    constexpr double memorySeconds = 24.0;
    constexpr double memoryLimit = 16.0;   // only a guard: the memory never runs away

    struct Settings
    {
        bool sync = false;            // grains on the song grid (note lengths in ms)
        double grainMs = 250.0;       // free: range of the delay; synced: length of a grain
        double delayMs = 100.0;
        double pitch = 0.0;           // semitones
        double spread = 0.0;          // cents: left down, right up
        double grainSkew = 0.0;       // 0..1: right side shorter by this share
        double delaySkew = 0.0;
        bool reverse = false;
        double regen = 0.0;           // 0..1
        Routing routing = Routing::turn;
        double smoothMs = 20.0;
        double lowCutHz = 0.0;        // 0: off
        double highCutHz = 0.0;       // 0: off
        double duckDb = 0.0;          // > 0 duck, < 0 gate
        double thresholdDb = -40.0;
        double attackMs = 100.0, releaseMs = 500.0;
        DuckTarget target = DuckTarget::output;
        double inputDb = 0.0, outputDb = 0.0;
        double blend = 1.0;           // 0..1
    };

    // Numbers found by measuring and fitting
    struct Tuning
    {
        double latencyMs = -0.2;      // every head reads this much later (may be early)
        double minDelayMs = 10.0;     // Delay never goes below this (free)
        double toneHz = 19000.0;      // gentle loss of treble in every pass (one pole)
        double outputDelayMs = 0.35;  // the wet output comes this much later than the regen path
        double minLowCutHz = 6.0;     // the low cut never goes below this (keeps DC out of the loop)
        double startPhase = 0.53;     // free: where in its grain the first head starts (at the start of the render)
        double peakReleaseMs = 16.0;  // how long the duck detector holds a peak
        double duckScaleDb = 0.0;     // dB that Attack and Release move (0: the whole depth)
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }

    // Second-order Butterworth section, bilinear with the corner on the frequency
    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
        bool on = false;

        void set (bool high, double hz, double rate)
        {
            on = hz > 0.0 && hz < rate * 0.49;
            if (! on)
                return;
            const double k = std::tan (M_PI * hz / rate), q = std::sqrt (0.5), n = 1.0 / (1.0 + k / q + k * k);
            if (high) { b0 = n; b1 = -2.0 * n; b2 = n; }
            else      { b0 = k * k * n; b1 = 2.0 * b0; b2 = b0; }
            a1 = 2.0 * (k * k - 1.0) * n;
            a2 = (1.0 - k / q + k * k) * n;
        }

        double process (double x)
        {
            if (! on)
                return x;
            const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = x; y2 = y1; y1 = y;
            return y;
        }

        void reset() { x1 = x2 = y1 = y2 = 0.0; }
    };

    // One pole low pass, matched at its corner
    struct OnePole
    {
        double a = 0.0, z = 0.0;
        void set (double hz, double rate) { const double w = std::tan (M_PI * std::min (hz, rate * 0.49) / rate); a = w / (1.0 + w); }
        double process (double x) { const double v = a * (x - z); const double y = v + z; z = y + v; return y; }
        void reset() { z = 0.0; }
    };

    class Processor
    {
    public:
        void prepare (double sampleRate)
        {
            rate = sampleRate;
            const size_t n = (size_t) std::ceil (memorySeconds * rate) + 8;
            for (auto& s : sides)
            {
                s.memory.assign (n, 0.0f);
                s.heads = {};
            }
            reset();
        }

        void reset()
        {
            for (auto& s : sides)
            {
                std::fill (s.memory.begin(), s.memory.end(), 0.0f);
                s.heads = {};
                s.late = {};
                s.high.reset(); s.low.reset(); s.tone.reset();
                s.last = 0.0;
                s.started = false;
            }
            write = 0;
            latePos = 0;
            peak = 0.0;
            duckDb = 0.0;
        }

        void setSettings (const Settings& s) { settings = s; }

        // songSamples: position of the first sample in the song (synced grains)
        void process (float* const* data, int channels, int count, double songSamples)
        {
            const auto& t = tuning();
            const Settings& s = settings;
            const double inGain = dbToGain (s.inputDb), outGain = dbToGain (s.outputDb);
            const double dry = std::cos (M_PI_2 * s.blend), wet = std::sin (M_PI_2 * s.blend);
            const double thr = dbToGain (s.thresholdDb);
            const double peakFall = std::exp (-1.0 / (std::max (0.1, t.peakReleaseMs) * 0.001 * rate));
            const double depth = std::abs (s.duckDb), scale = t.duckScaleDb > 0.0 ? t.duckScaleDb : depth;
            const double attackStep = scale / std::max (1.0, s.attackMs * 0.001 * rate);
            const double releaseStep = scale / std::max (1.0, s.releaseMs * 0.001 * rate);
            const bool gate = s.duckDb < 0.0;
            const size_t size = sides[0].memory.size();
            lateDelay = (size_t) std::clamp (std::lround (t.outputDelayMs * 0.001 * rate), 0L, (long) lateSize - 1);

            for (int c = 0; c < 2; ++c)
            {
                auto& side = sides[(size_t) c];
                side.plan = planFor (c);
                side.high.set (false, s.highCutHz, rate);
                side.low.set (true, std::max (s.lowCutHz, t.minLowCutHz), rate);
                side.tone.set (t.toneHz, rate);
            }

            for (int i = 0; i < count; ++i)
            {
                const double xl = data[0][i], xr = channels > 1 ? data[1][i] : xl;
                const double il = xl * inGain, ir = xr * inGain;

                // the detector hears the input
                peak = std::max (std::max (std::abs (il), std::abs (ir)), peak * peakFall);
                const bool over = peak > thr;
                const bool down = depth > 0.0 && (gate ? ! over : over);
                // a duck goes down with Attack and comes back with Release, a gate opens with Attack and closes with Release
                const double downStep = gate ? releaseStep : attackStep, upStep = gate ? attackStep : releaseStep;
                duckDb = down ? std::min (depth, duckDb + downStep) : std::max (0.0, duckDb - upStep);
                const double duck = dbToGain (-duckDb);
                const double duckOut = s.target != DuckTarget::regen ? duck : 1.0;
                const double duckBack = s.target != DuckTarget::output ? duck : 1.0;

                const double song = songSamples + i;
                double y[4];

                for (int c = 0; c < 2; ++c)
                {
                    auto& side = sides[(size_t) c];
                    double v = readGrains (side, song);
                    v = side.high.process (v);
                    v = side.low.process (v);
                    y[c] = side.tone.process (v);
                }

                // the way out is a little longer than the regen path
                for (int c = 0; c < 2; ++c)
                {
                    auto& line = sides[(size_t) c].late;
                    line[latePos] = (float) y[c];
                    y[c + 2] = line[(latePos + lateSize - lateDelay) % lateSize];
                }
                latePos = (latePos + 1) % lateSize;

                const double g = s.regen * duckBack;
                const double yl = y[0], yr = y[1];
                double wl = il, wr = ir;

                switch (s.routing)
                {
                    case Routing::turn:
                        wl += g * std::sqrt (0.5) * (yl - yr);
                        wr += g * std::sqrt (0.5) * (yl + yr);
                        break;
                    case Routing::apart:
                        wl += g * yl;
                        wr += g * yr;
                        break;
                    case Routing::bounce:
                        wl += g * yr;
                        wr = yl;
                        break;
                }

                sides[0].memory[write] = (float) std::clamp (wl, -memoryLimit, memoryLimit);
                sides[1].memory[write] = (float) std::clamp (wr, -memoryLimit, memoryLimit);
                write = write + 1 < size ? write + 1 : 0;

                data[0][i] = (float) (xl * dry + clip (y[2] * duckOut * outGain) * wet);
                if (channels > 1)
                    data[1][i] = (float) (xr * dry + clip (y[3] * duckOut * outGain) * wet);
            }
        }

    private:
        // How the heads of one side move, from the settings
        struct Plan
        {
            double speed = 1.0;      // read speed, below 0 backwards
            double grain = 0.0;      // samples per grain
            double start = 0.0;      // delay at the start of a grain (samples)
            double slope = 0.0;      // delay change per sample
            double fade = 0.0;       // samples of the crossfade
            bool sync = false;
        };

        struct Head
        {
            bool on = false;
            double start = 0.0, slope = 0.0;   // delay at its start, change per sample
            double age = 0.0;                  // samples since its start (below 0 while it fades in)
            double length = 0.0, half = 0.0;   // grain and half a fade (samples)
            bool fadeIn = false;
        };

        static constexpr size_t lateSize = 4096;

        struct Side
        {
            std::vector<float> memory;
            std::array<float, lateSize> late {};
            std::array<Head, 2> heads {};
            int current = 0;
            Plan plan;
            double next = 0.0;                 // free: age of the current head when the next one starts
            double index = -1.0;               // synced: grain number in the song
            bool started = false;
            Biquad high, low;
            OnePole tone;
            double last = 0.0;
        };

        Plan planFor (int c) const
        {
            const auto& t = tuning();
            const Settings& s = settings;
            const double ms = rate * 0.001;
            Plan p;
            const double cents = std::clamp (s.pitch * 100.0 + (c == 0 ? -1.0 : 1.0) * s.spread, -3600.0, 3600.0);
            p.speed = std::pow (2.0, cents / 1200.0) * (s.reverse ? -1.0 : 1.0);
            const double k = 1.0 - p.speed;
            const double grainMs = std::max (1.0, s.grainMs * (c == 1 ? 1.0 - s.grainSkew : 1.0));
            const double delayMs = s.delayMs * (c == 1 ? 1.0 - s.delaySkew : 1.0);
            p.sync = s.sync;
            p.slope = k;

            if (s.sync)
            {
                p.grain = grainMs * ms;
                // where the head starts: pitched down or reversed right after Delay, at pitch 0 one
                // Smooth later; pitched up it starts higher and ends one Smooth after Delay
                const double smooths = k > 1.0e-9 ? 0.0 : 1.0;
                const double base = (delayMs + smooths * s.smoothMs + t.latencyMs) * ms;
                p.start = k >= 0.0 ? base : base - k * p.grain;
            }
            else
            {
                const double range = grainMs * ms, base = (std::max (delayMs, t.minDelayMs) + t.latencyMs) * ms;

                if (std::abs (k) < 1.0e-9)
                {
                    p.grain = range;
                    p.start = base + 0.5 * range;
                    p.slope = 0.0;
                }
                else
                {
                    p.grain = range / std::abs (k);
                    p.start = k > 0.0 ? base : base + range;
                }
            }

            if (std::abs (k) < 1.0e-9)    // a still head reads whole samples: no loss of treble
            {
                p.slope = 0.0;
                p.start = std::round (p.start);
            }

            p.grain = std::max (p.grain, 2.0);
            p.fade = std::max (1.0, std::min (s.smoothMs * ms, 0.5 * p.grain));
            return p;
        }

        // A head plays its grain from age 0 to `grain`; the fades are centred
        // on both ends, so it reads half a fade beyond its range there.
        void startHead (Side& side, double age, bool fadeIn)
        {
            const Plan& p = side.plan;
            side.current ^= 1;
            auto& h = side.heads[(size_t) side.current];
            h.on = true;
            h.start = p.start;
            h.slope = p.slope;
            h.length = p.grain;
            h.half = 0.5 * p.fade;
            h.age = fadeIn ? age - h.half : age;
            h.fadeIn = fadeIn;
            side.next = h.length - h.half;     // age of this head when the next one comes in
        }

        double readGrains (Side& side, double song)
        {
            const Plan& p = side.plan;
            auto& cur = side.heads[(size_t) side.current];

            if (p.sync)
            {
                const double index = std::floor ((song + 0.5 * p.fade) / p.grain);
                if (index != side.index)
                {
                    const bool first = side.index < 0.0;
                    side.index = index;
                    startHead (side, first ? song - index * p.grain : 0.0, ! first);
                }
            }
            else if (! side.started)
            {
                side.started = true;
                startHead (side, tuning().startPhase * p.grain, false);
            }
            else if (cur.age >= side.next)
                startHead (side, 0.0, true);

            double sum = 0.0;
            for (auto& h : side.heads)
            {
                if (! h.on)
                    continue;
                const double half = std::max (h.half, 0.5);
                const double in = h.fadeIn ? std::clamp ((h.age + half) / (2.0 * half), 0.0, 1.0) : 1.0;
                const double out = std::clamp ((h.length + half - h.age) / (2.0 * half), 0.0, 1.0);
                const double g = std::min (in, out);
                const double d = std::clamp (h.start + h.slope * h.age, 1.0, (double) side.memory.size() - 4.0);
                sum += g * read (side.memory, d);
                h.age += 1.0;
                if (h.age > h.length + half) h.on = false;
            }
            return sum;
        }

        // Value `d` samples before the next write, straight line between the samples (the target
        // sound reads the same way: pitched down, its images reach up into the treble)
        double read (const std::vector<float>& m, double d) const
        {
            const long n = (long) m.size();
            const double pos = (double) write - d;
            const double fl = std::floor (pos);
            long i = ((long) fl) % n;
            if (i < 0) i += n;
            const long i1 = i + 1 == n ? 0 : i + 1;
            return m[(size_t) i] + (pos - fl) * (m[(size_t) i1] - m[(size_t) i]);
        }

        static double clip (double v) { return std::clamp (v, -ceiling, ceiling); }
        static constexpr double ceiling = 0.9886; // -0.1 dBFS

        double rate = 44100.0;
        Settings settings;
        std::array<Side, 2> sides;
        size_t write = 0;
        double peak = 0.0, duckDb = 0.0;
        size_t latePos = 0, lateDelay = 0;
    };
}
