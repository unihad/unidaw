#pragma once

// Signal path of the built-in "Eddy" (phaser) without engine or JUCE
// dependencies (the plugin in Eddy.cpp wraps it; an offline harness can run
// it on raw samples).
//
//   in -> Input -> 2x up -> stage 1 -> phaser (once, or twice in a row)
//      -> Output -> stage 2 -> limit at full scale -> 2x down
//      -> blend with the dry input -> out
//   in -> peak per control block -> motion -> center, resonance, ring shift
//
// The phaser mixes the signal with a copy that ran through a chain of equal
// first-order all-passes. Where the copy comes back upside down there is a
// notch. A second chain feeds the signal back: that is the resonance, and
// with its own length and place its peaks do not have to sit on those of
// the first chain. Center is the frequency of the first peak above the
// lowest notch (polarity negative: of the first peak).
//
// The oversampler, the soft curve and the limit are in FilterCore.h, the
// motion in FilterMotion.h. One motion moves both sides; Spread puts the
// right side above the left one.

#include "FilterCore.h"
#include "FilterMotion.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace dawd::eddy
{
    constexpr int maxStages = 24;

    // clean: linear up to the limit. front: the stage behind Input only.
    // both: also the one behind Output.
    enum class Color { clean, front, both };

    // Settings of the knobs
    struct Settings
    {
        int stages = 6;                                          // 2..24
        bool positive = true;                                    // the copy adds at 0 Hz (full lows), else it cancels
        bool doubled = false;                                    // two phasers in a row, the resonance split between them
        bool deep = true;                                        // the notches stay deep with resonance
        double centerHz = 600.0, resonanceDb = 6.0;
        int ringStages = 0;                                      // 1..24, 0 = like stages
        bool ringPositive = true;
        double ringShift = 0.0;                                  // octaves from the center
        double depth = 0.0;                                      // 0..1, scales the three below
        double centerMotion = 0.0;                               // octaves at motion 1
        double resonanceMotion = 0.0;                            // dB at motion 1
        double ringMotion = 0.0;                                 // octaves at motion 1
        bool opposite = false;                                   // the right side moves the other way
        double spread = 0.0;                                     // octaves the right side sits above the left one
        double inputDb = 0.0, outputDb = 0.0;
        Color color = Color::both;
        double blend = 1.0;                                      // 0 dry .. 1 wet
        motion::Settings motion;
    };

    // Position of the song for the block that process() gets
    struct Position
    {
        double pulses = 0.0;           // at the first sample
        double pulsesPerSecond = 2.0;
    };

    // Measured numbers of the two stages
    inline filter::Curve& frontCurve()
    {
        static filter::Curve c { 0.6330, 0.1102, 0.6800, 0.0392, 0.3947, 0.3905 };
        return c;
    }

    inline filter::Curve& backCurve()
    {
        static filter::Curve c { 0.0647, -0.5986, 0.8743, 0.6654, 0.1560, 0.6284 };
        return c;
    }

    // First-order high pass
    class LowCut
    {
    public:
        void prepare (double sampleRate, double hz)
        {
            const double w = std::tan (filter::pi * hz / sampleRate);
            b = 1.0 / (1.0 + w);
            a = (1.0 - w) / (1.0 + w);
            x1 = y1 = 0.0;
        }

        double process (double x)
        {
            y1 = b * (x - x1) + a * y1;
            x1 = x;
            return y1;
        }

    private:
        double a = 1.0, b = 1.0, x1 = 0.0, y1 = 0.0;
    };

    // Chain of equal first-order all-passes
    class Chain
    {
    public:
        double process (double x, int stages, double a)
        {
            for (int i = 0; i < stages; ++i)
            {
                auto& s = state[(size_t) i];
                const double y = a * x + s;
                s = x - a * y;
                x = y;
            }

            return x;
        }

        void clearFrom (int stages) { std::fill (state.begin() + std::clamp (stages, 0, maxStages), state.end(), 0.0); }

    private:
        std::array<double, (size_t) maxStages> state {};
    };

    // One channel of the phaser; runs at the oversampled rate
    class Phaser
    {
    public:
        static constexpr double lowestHz = 5.0, highestHz = 20000.0, highestRingHz = 24000.0;

        // seed: the hiss of each channel is its own, and the same in every render
        void prepare (double oversampledRate, uint32_t seed)
        {
            *this = {};
            rate = oversampledRate;
            random = seed;
        }

        // The phaser slides to the new setting within `steps` calls of process()
        void set (const Settings& s, double hz, double resonanceDb, double ringShift, int steps)
        {
            stages = std::clamp (s.stages, 2, maxStages);
            const int ring = s.ringStages > 0 ? std::min (s.ringStages, maxStages) : stages;
            positive = s.positive;
            ringPositive = s.ringPositive;
            deep = s.deep;
            const int runs = s.doubled ? 2 : 1;
            // one chain for both as long as they are the same
            const bool same = ring == stages && ringPositive == positive && ringShift == 0.0;

            for (int i = 0; i < (int) units.size(); ++i)
            {
                auto& u = units[(size_t) i];

                if (i >= runs)
                    u = {};

                u.main.clearFrom (stages);

                if (! same && shared)
                    u.ring = u.main;       // goes on from the same place

                u.ring.clearFrom (ring);
            }

            shared = same;
            ringStages = ring;
            count = runs;

            const double res = std::clamp (resonanceDb, 0.0, filter::maxResonanceDb) / runs;
            // two in a row: strong resonances grow slower
            const double sharp = runs > 1 && res > 20.0 ? 20.0 + 13.0 * (1.0 - std::exp ((20.0 - res) / 22.0)) : res;
            goal.main = coefficient (hz, stages, positive, highestHz);
            goal.ring = coefficient (hz * std::exp2 (ringShift), ring, ringPositive, highestRingHz);
            goal.gain = filter::dbToGain (-std::min (runs > 1 ? 13.85 : 23.8, 0.25 * res));
            goal.feedback = (ringPositive ? 1.0 : -1.0) * (1.0 - filter::dbToGain (-sharp));
            // hiss that keeps a strong resonance ringing
            goal.hiss = runs * res > 14.0 ? filter::dbToGain (-80.6 + 6.5 * std::min (0.0, runs * res - 32.1)) : 0.0;

            if (std::exchange (fresh, false) || steps < 1)
                now = goal;

            left = std::max (1, steps);
        }

        double process (double x)
        {
            if (left > 0)
            {
                const double f = 1.0 / left--;
                now.main += (goal.main - now.main) * f;
                now.ring += (goal.ring - now.ring) * f;
                now.gain += (goal.gain - now.gain) * f;
                now.feedback += (goal.feedback - now.feedback) * f;
                now.hiss += (goal.hiss - now.hiss) * f;
            }

            if (now.hiss > 0.0)
            {
                const double n = noise();
                x += now.hiss * (n - lastNoise);
                lastNoise = n;
            }

            for (int i = 0; i < count; ++i)
            {
                auto& u = units[(size_t) i];
                const double in = now.gain * x, loop = in + now.feedback * (shared ? u.turned : u.back);
                const double direct = deep ? loop : in;
                x = 0.5 * ((positive ? direct : -direct) + u.turned);
                // both chains come back one step later
                u.turned = u.main.process (loop, stages, now.main);

                if (! shared)
                    u.back = u.ring.process (loop, ringStages, now.ring);
            }

            return x;
        }

    private:
        // Evenly spread, rms 1
        double noise()
        {
            random = random * 1664525u + 1013904223u;
            return ((double) random / 4294967295.0 - 0.5) * 3.4641016;
        }

        struct Coefs { double main = 0.0, ring = 0.0, gain = 1.0, feedback = 0.0, hiss = 0.0; };
        struct Unit { Chain main, ring; double turned = 0.0, back = 0.0; };

        // All-pass coefficient that brings the chain back in phase (positive:
        // after a whole turn, negative: after half a turn) at hz. Short
        // chains never turn that far: their stages sit an octave above.
        double coefficient (double hz, int n, bool wholeTurn, double highest) const
        {
            const double turn = (wholeTurn ? 1.0 : 0.5) / n;   // per stage
            const bool isShort = turn >= 0.5;
            const double t = std::tan (filter::pi * std::min (std::clamp (isShort ? 2.0 * hz : hz, lowestHz, highest), 0.45 * rate) / rate)
                                 / (isShort ? 1.0 : std::tan (filter::pi * turn));
            return (t - 1.0) / (t + 1.0);
        }

        double rate = 88200.0, lastNoise = 0.0;
        uint32_t random = 1;
        int stages = 6, ringStages = 6, count = 1, left = 0;
        bool positive = true, ringPositive = true, deep = true, shared = true, fresh = true;
        Coefs now, goal;
        std::array<Unit, 2> units {};
    };

    class Processor
    {
    public:
        static constexpr int latencySamples = filter::Oversampler::latencySamples;

        void prepare (double sampleRate, int numChannels)
        {
            rate = sampleRate;
            control = std::max (1, (int) std::lround (32.0 * rate / 44100.0));
            channels.assign ((size_t) std::max (0, numChannels), {});
            reset();
        }

        void reset()
        {
            uint32_t seed = 1;

            for (auto& c : channels)
            {
                c = {};
                c.first.prepare (2.0 * rate, 5.0);
                c.second.prepare (2.0 * rate, 5.0);
                c.middle.prepare (2.0 * rate, 10.0);
                c.phaser.prepare (2.0 * rate, seed);
                seed += 0x3c6ef372u;
            }

            source.reset();
            peak = 0.0;
            fill = dryPos = 0;
            fresh = true;
        }

        void setSettings (const Settings& s) { settings = s; }

        void process (float* const* data, int numChannels, int numSamples, const Position& pos)
        {
            const auto& s = settings;
            const int chans = std::min (numChannels, (int) channels.size());
            const double perSample = pos.pulsesPerSecond / rate, in = filter::dbToGain (s.inputDb), nextGain = filter::dbToGain (s.outputDb);
            const double mix = std::clamp (s.blend, 0.0, 1.0) * filter::pi / 2.0, wet = std::sin (mix), dry = std::cos (mix);
            const auto front = frontCurve(), back = backCurve();

            for (int i = 0; i < numSamples; ++i)
            {
                if (fill == 0)
                {
                    moveTo (chans, source.advance (s.motion, peak, control / rate, pos.pulses + (i + control) * perSample, pos.pulsesPerSecond));
                    peak = 0.0;

                    if (std::exchange (fresh, false))
                        gain = nextGain;
                }

                gain += (nextGain - gain) / (control - fill);

                for (int c = 0; c < chans; ++c)
                {
                    auto& st = channels[(size_t) c];
                    const double x = data[c][i];
                    peak = std::max (peak, std::abs (x));
                    const double y = st.oversampler.process (x * in, [&] (double u) {
                        if (s.color != Color::clean)
                            u = st.first.process (front.at (u));

                        u = st.middle.process (st.phaser.process (u)) * gain;

                        if (s.color != Color::clean)
                            u = st.second.process (s.color == Color::both ? -back.at (-u) : u);

                        return filter::clip (u);
                    });
                    data[c][i] = (float) (wet * y + dry * std::exchange (st.dry[(size_t) dryPos], x));
                }

                if (++fill == control)
                    fill = 0;

                if (++dryPos == latencySamples)
                    dryPos = 0;
            }
        }

    private:
        struct Channel
        {
            LowCut first, middle, second;
            filter::Oversampler oversampler;
            Phaser phaser;
            std::array<double, (size_t) latencySamples> dry {};
        };

        // Where everything slides to within the next control block
        void moveTo (int chans, double motion)
        {
            const auto& s = settings;

            for (int c = 0; c < chans; ++c)
            {
                const double amount = s.depth * (s.opposite && c == 1 ? 1.0 - motion : motion);
                // the far end stays within the range, depth and motion are a share of the way there
                const double start = std::clamp (s.centerHz * (c == 1 ? std::exp2 (s.spread) : 1.0), Phaser::lowestHz, Phaser::highestHz);
                const double way = std::log2 (std::clamp (start * std::exp2 (s.centerMotion), Phaser::lowestHz, Phaser::highestHz) / start);
                const double hz = start * std::exp2 (way * amount);
                const auto ringHz = [&] (double octaves) { return std::clamp (start * std::exp2 (octaves), Phaser::lowestHz, Phaser::highestRingHz); };
                const double ringWay = std::log2 (ringHz (s.ringShift + s.ringMotion) / ringHz (s.ringShift));
                channels[(size_t) c].phaser.set (s, hz, s.resonanceDb + s.resonanceMotion * amount, s.ringShift + ringWay * amount, 2 * control);
            }
        }

        double rate = 44100.0, gain = 1.0, peak = 0.0;
        int control = 32, fill = 0, dryPos = 0;
        Settings settings;
        motion::Motion source;
        bool fresh = true;
        std::vector<Channel> channels;
    };
}
