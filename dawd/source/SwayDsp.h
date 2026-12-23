#pragma once

// Signal path of the built-in "Sway" (auto panner) without engine or JUCE
// dependencies (the plugin in Sway.cpp wraps it; an offline harness can run
// it on raw samples).
//
//   in -> level -> left and right gain of the place -> 4x up -> clipper at
//      full scale -> 4x down -> blend with the dry input -> out
//   in -> peak per control block -> follower (threshold, rise, fall)
//      -> rate, center and span
//   in -> low cut -> delay -> hit detector -> the two hit motions
//
// The sides never mix: the left gain is the cosine, the right one the sine
// of half the angle between "hard left" (-90 degrees) and the place, so the
// power stays the same everywhere. Past 90 degrees the far side comes back
// with inverted sign, which sounds wider than the speakers.
//
// The place is center + path * span / 2, with the path from -1 (left) to 1
// (right). The sweep and step motions read it from the position in the
// song, so a render always sounds the same; one sweep cycle, one step or
// one random place per pulse of Rate. Glide softens the jumps. The audio
// waits one control block (32 samples at 44.1 kHz) for the detectors.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace dawd::sway
{
    constexpr double pi = 3.14159265358979323846;

    enum class Motion { sweepLeft, sweepRight, sideToSide, stepsLeft, stepsRight, stepsBoth, random, hitSwap, hitRandom };

    // Settings of the knobs
    struct Settings
    {
        Motion motion = Motion::sideToSide;
        double center = 0.0;                       // degrees, -105..105 (right above 0)
        double span = 180.0;                       // degrees from end to end, 0..210
        double glide = 0.0;                        // 0..1
        double swing = 0.0;                        // -1..1: first of two pulses 0.75..1.25 long
        double shift = 0.0;                        // -0.5..0.5 pulses, above 0 = later
        int steps = 3;                             // places of the step motions
        int hits = 1;                              // hits per move
        double hitDb = -18.0;                      // dBFS, peak
        double hitCutHz = 200.0;                   // low cut before the hit detector
        double rateFollow = 0.0;                   // octaves with the follower fully open (free rate only)
        double centerFollow = 0.0, spanFollow = 0.0;   // degrees with the follower fully open
        double threshDb = -20.0;                   // dBFS, peak
        double riseMs = 50.0, fallMs = 1000.0;     // time to about 98 %
        bool gate = false;
        double levelDb = 0.0;
        double blend = 1.0;                        // 0 dry .. 1 wet
    };

    // Every measured or fitted number in one place
    struct Tuning
    {
        double edge = 0.0106;           // way back of a one-way sweep without glide (cycles)
        double swapEdge = 0.0036;       // shortest way over of "side to side" (cycles)
        double sawGlide = 0.251;        // way back of a one-way sweep at full glide (cycles, plus edge)
        double stepEdge = 0.002;        // shortest change of a step or random place (pulses)
        double hitMs = 2000.0;          // hit motion: side to side at full glide
        double hitDecades = 3.3;        // ... and how much faster without glide
        double hitFloorMs = 4.7;
        double hitRelease = 0.0134;     // seconds
        double hitRearmDb = 4.75;       // the next hit needs the level this far below Hit Level first
        double hitDelay = 0.003;        // seconds from the peak to the hit
        double limit = 105.0;           // degrees
        double levelSlope = 4.0;        // follower "level" per peak above the threshold (full scale = 1)
        double gateSlope = 256.0;       // "gate": the same, practically a switch
        double timeFactor = 0.25;       // time constant / displayed time
        double leadSeconds = -0.0029;   // the pattern runs this far ahead of the audio (below 0: behind)
        double clipHard = 84.0;         // hardness of the clipper knee
        double upHz = 0.47, downHz = 0.4787;  // corners of the oversampling filters / sample rate
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }

    inline bool followsHits (Motion m) { return m == Motion::hitSwap || m == Motion::hitRandom; }

    // Random place -1..1, always the same one for the same number
    inline double randomPlace (std::int64_t number)
    {
        auto x = (std::uint64_t) number + 0x9e3779b97f4a7c15ull;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
        x ^= x >> 31;
        return (double) (x >> 11) / (double) (1ull << 53) * 2.0 - 1.0;
    }

    // Place of a step: evenly from side to side, "both" walks back again
    inline double stepPlace (Motion m, int steps, std::int64_t number)
    {
        const std::int64_t n = std::max (2, steps), cycle = m == Motion::stepsBoth ? 2 * n - 2 : n;
        auto i = ((number % cycle) + cycle) % cycle;

        if (i >= n)
            i = cycle - i;

        const double place = 2.0 * (double) i / (double) (n - 1) - 1.0;
        return m == Motion::stepsLeft ? -place : place;
    }

    // Path -1..1 of the song-driven motions at a position in pulses
    inline double pathAt (const Tuning& t, const Settings& s, double pulses)
    {
        // swing: within each pair of pulses
        const double pair = std::floor (pulses / 2.0), in = pulses - 2.0 * pair;
        const double first = 1.0 + 0.25 * std::clamp (s.swing, -1.0, 1.0);
        const double p = 2.0 * pair + (in < first ? in / first : 1.0 + (in - first) / (2.0 - first)) - s.shift;
        const double whole = std::floor (p), u = p - whole, glide = std::clamp (s.glide, 0.0, 1.0);
        const auto number = (std::int64_t) whole;

        switch (s.motion)
        {
            case Motion::sweepLeft:
            case Motion::sweepRight:
            {
                // quick way to the start side, then the sweep; "right" is the mirror in time
                const double back = t.edge + t.sawGlide * glide, v = s.motion == Motion::sweepLeft ? u : 1.0 - u;
                return v < back ? 2.0 * v / back - 1.0 : 1.0 - 2.0 * (v - back) / (1.0 - back);
            }

            case Motion::sideToSide:
            {
                // left, then right; the way over ends on the half and the full pulse
                const double half = u < 0.5 ? u : u - 0.5, way = std::max (t.swapEdge, 0.5 * glide);
                const double x = std::max (0.0, 1.0 - (0.5 - half) / way) * 2.0 - 1.0;
                return u < 0.5 ? x : -x;
            }

            case Motion::stepsLeft:
            case Motion::stepsRight:
            case Motion::stepsBoth:
            {
                // the way to the next place ends on the pulse
                const double way = std::max (t.stepEdge, glide), x = std::max (0.0, 1.0 - (1.0 - u) / way);
                const double a = stepPlace (s.motion, s.steps, number), b = stepPlace (s.motion, s.steps, number + 1);
                return a + (b - a) * (0.5 - 0.5 * std::cos (pi * x));
            }

            case Motion::random:
            {
                // the way to the new place starts on the pulse
                const double x = std::min (1.0, u / std::max (t.stepEdge, glide));
                const double a = randomPlace (number - 1), b = randomPlace (number);
                return a + (b - a) * x;
            }

            default:
                return 0.0;
        }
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
        double pulses = 0.0;           // at the first sample
        double pulsesPerSecond = 2.0;
        bool running = true;           // false: the song stands, the pattern runs on by itself
        bool free = false;             // not tied to the beat: Rate Follow may change the speed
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
            hitCutHz = 0.0;
            hitWait.assign ((size_t) std::max (0L, std::lround (tuning().hitDelay * rate)), 0.0);
            reset();
        }

        void reset()
        {
            for (auto& c : channels)
            {
                c = {};
                c.wait.assign ((size_t) control, 0.0);
                c.dry.assign ((size_t) latencySamples (rate), 0.0);
            }

            env = peak = hitPeak = hitEnv = 0.0;
            std::fill (hitWait.begin(), hitWait.end(), 0.0);
            hitPos = 0;
            armed = true;
            counted = 0;
            moves = 0;
            path = target = -1.0;
            speed = 0.0;
            fill = dryPos = 0;
            fresh = true;
        }

        void setSettings (const Settings& s) { settings = s; }

        void process (float* const* data, int numChannels, int numSamples, const Position& pos)
        {
            const auto& t = tuning();
            const int chans = std::min (numChannels, (int) channels.size());
            const double perSample = pos.pulsesPerSecond / rate;
            lead = pos.pulsesPerSecond * (t.leadSeconds - control / rate);
            free = pos.free;

            if (pos.running)
            {
                // start, seek, loop: take the place of the song at once
                if (fresh || ! wasRunning || std::abs (pos.pulses - song) > 0.01)
                    phase = pos.pulses;

                song = pos.pulses;
            }
            else if (fresh)
            {
                song = phase = 0.0;
            }

            wasRunning = pos.running;
            setHitCut (settings.hitCutHz);

            if (fresh)
            {
                for (int c = 0; c < chans; ++c)
                    channels[(size_t) c].gain = channels[(size_t) c].next = gainOf (c);

                fresh = false;
            }

            const double level = dbToGain (settings.levelDb), mix = std::clamp (settings.blend, 0.0, 1.0) * pi / 2.0;
            const double wet = std::sin (mix), dry = std::cos (mix);

            for (int i = 0; i < numSamples; ++i)
            {
                if (fill == 0)
                    advance (control * perSample);

                const double ramp = (double) (fill + 1) / control;
                double hit = 0.0;

                for (int c = 0; c < chans; ++c)
                {
                    auto& st = channels[(size_t) c];
                    const double in = data[c][i];
                    peak = std::max (peak, std::abs (in));
                    hit = std::max (hit, std::abs (lowCut (st, in)));
                    const double x = std::exchange (st.wait[(size_t) fill], in);
                    const double through = std::exchange (st.dry[(size_t) dryPos], in);
                    data[c][i] = (float) (wet * oversampledClip (t, st, x * level * (st.gain + (st.next - st.gain) * ramp)) + dry * through);
                }

                if (! hitWait.empty())
                {
                    hit = std::exchange (hitWait[(size_t) hitPos], hit);

                    if (++hitPos == (int) hitWait.size())
                        hitPos = 0;
                }

                hitPeak = std::max (hitPeak, hit);
                song += perSample;

                if (++fill == control)
                    fill = 0;

                if (++dryPos == latencySamples (rate))
                    dryPos = 0;
            }
        }

    private:
        struct Channel
        {
            double gain = 1.0, next = 1.0;
            std::vector<double> wait, dry;
            double s1 = 0.0, s2 = 0.0;   // low cut of the hit detector
            std::array<double, (size_t) phaseTaps> up {};
            std::array<double, (size_t) taps> down {};
            int upPos = 0, downPos = 0;
        };

        // Gain of one side at the current place; from the third channel on the audio passes
        double gainOf (int channel) const
        {
            if (channels.size() < 2 || channel > 1)
                return 1.0;

            const auto& t = tuning();
            const double way = followsHits (settings.motion) ? path : pathAt (t, settings, phase + lead);
            const double span = std::max (0.0, settings.span + settings.spanFollow * env);
            const double place = std::clamp (settings.center + settings.centerFollow * env + way * span / 2.0, -t.limit, t.limit);
            const double angle = (place + 90.0) / 2.0 * pi / 180.0;
            return channel == 0 ? std::cos (angle) : std::sin (angle);
        }

        // One control block on: detectors from the last block, position and
        // gains for the end of the next one
        void advance (double pulses)
        {
            const auto& t = tuning();
            const double seconds = control / rate;
            const double over = peak - dbToGain (settings.threshDb);
            const double open = std::clamp ((settings.gate ? t.gateSlope : t.levelSlope) * over, 0.0, 1.0);
            const double tau = std::max (1e-5, (open > env ? settings.riseMs : settings.fallMs) * 0.001 * t.timeFactor);
            env += (open - env) * (1.0 - std::exp (-seconds / tau));
            peak = 0.0;
            detectHit (seconds);

            if (wasRunning && (! free || settings.rateFollow == 0.0))
                phase = song + pulses;
            else
                phase += pulses * (free ? 1.0 + env * (std::exp2 (settings.rateFollow) - 1.0) : 1.0);

            if (path != target)
                path = target > path ? std::min (target, path + speed * seconds) : std::max (target, path - speed * seconds);

            for (int c = 0; c < (int) channels.size(); ++c)
            {
                auto& st = channels[(size_t) c];
                st.gain = st.next;
                st.next = gainOf (c);
            }
        }

        // A hit: the peak after the low cut passes Hit Level, after it was
        // clearly below; every n-th hit (Hits) moves the place
        void detectHit (double seconds)
        {
            const auto& t = tuning();
            const double level = dbToGain (settings.hitDb);
            hitEnv = std::max (hitPeak, hitEnv * std::exp (-seconds / t.hitRelease));
            hitPeak = 0.0;

            if (hitEnv < level * dbToGain (-t.hitRearmDb))
                armed = true;

            if (! armed || hitEnv < level)
                return;

            armed = false;

            if (++counted < settings.hits)
                return;

            counted = 0;
            const bool swap = settings.motion != Motion::hitRandom;
            target = swap ? (target < 0.0 ? 1.0 : -1.0) : randomPlace (++moves);
            const double ms = (swap ? 1.0 : 0.5) * t.hitMs * std::pow (10.0, -t.hitDecades * (1.0 - std::clamp (settings.glide, 0.0, 1.0)));
            // a swap keeps its speed, also when the next hit turns it around half-way
            speed = (swap ? 2.0 : std::abs (target - path)) / (std::max (swap ? t.hitFloorMs : 0.5 * t.hitFloorMs, ms) * 0.001);
        }

        // Second-order high pass (Butterworth)
        void setHitCut (double hz)
        {
            if (hz == hitCutHz)
                return;

            hitCutHz = hz;
            const double w = std::tan (pi * std::clamp (hz / rate, 1e-5, 0.45)), q = std::sqrt (2.0), d = 1.0 + q * w + w * w;
            b0 = 1.0 / d;
            a1 = 2.0 * (w * w - 1.0) / d;
            a2 = (1.0 - q * w + w * w) / d;
        }

        double lowCut (Channel& st, double x) const
        {
            const double y = b0 * x + st.s1;
            st.s1 = -2.0 * b0 * x - a1 * y + st.s2;
            st.s2 = b0 * x - a2 * y;
            return y;
        }

        double oversampledClip (const Tuning& t, Channel& st, double x) const
        {
            st.up[(size_t) st.upPos] = x;
            double y = 0.0;

            for (int p = 0; p < os; ++p)
            {
                double u = 0.0;

                for (int k = 0; k < phaseTaps; ++k)
                    u += upFir[(size_t) (p + k * os)] * st.up[(size_t) ((st.upPos - k) & (phaseTaps - 1))];

                st.down[(size_t) st.downPos] = clip (t, u);
                st.downPos = (st.downPos + 1) & (taps - 1);

                // read at the first of the four: a delay of whole samples, so Blend adds in phase
                if (p == 0)
                    for (int k = 0; k < taps; ++k)
                        y += downFir[(size_t) k] * st.down[(size_t) ((st.downPos - 1 - k) & (taps - 1))];
            }

            st.upPos = (st.upPos + 1) & (phaseTaps - 1);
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
        int control = 32, fill = 0, dryPos = 0;
        Settings settings;
        double env = 0.0, peak = 0.0;                      // follower
        std::vector<double> hitWait;    // the hit signal, hitDelay late
        int hitPos = 0;
        double hitPeak = 0.0, hitEnv = 0.0, hitCutHz = 0.0, b0 = 1.0, a1 = 0.0, a2 = 0.0;
        bool armed = true;
        int counted = 0;
        std::int64_t moves = 0;
        double path = -1.0, target = -1.0, speed = 0.0;    // place of the hit motions
        double phase = 0.0, song = 0.0, lead = 0.0;
        bool fresh = true, wasRunning = false, free = false;
        std::array<double, (size_t) taps> upFir {}, downFir {};
        std::vector<Channel> channels;
    };
}
