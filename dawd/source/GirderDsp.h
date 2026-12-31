#pragma once

#include <algorithm>
#include <array>
#include <cmath>

// Signal path of the built-in bus compressor "Girder". No engine or JUCE
// code in here: the plugin (Girder.h) and an offline harness use the same
// class.
//
// The detector takes the sample peak in dB, each channel on its own. What lies
// above the threshold, times 1 - 1/ratio, is the wanted gain reduction. That
// reduction is smoothed in dB: one pole on the way down (Catch), one pole on
// the way back (Recover). Every ratio has a threshold of its own, so a higher
// ratio starts later. The gain touches the signal directly: no colour, no
// latency. Paired channels both get the deeper of the two reductions.
//
// Recover "Auto" has a second, slow store. The gain comes back to that store
// first and with it to zero: after a short hit the way back is fast, after a
// long loud part it starts late and takes longer. How the store fills depends
// on Catch.
namespace dawd::girder
{
    struct Tuning
    {
        std::array<double, 6> ratio     { 1.5, 2.0, 3.0, 4.0, 5.0, 10.0 };
        std::array<double, 6> threshold { -32.0, -29.0, -25.0, -24.0, -23.3, -20.2 };   // dBFS at Onset 0
        std::array<double, 6> catchMs   { 0.44815, 1.34445, 4.4815, 13.4445, 44.815, 134.445 };   // of the loop: the gain itself falls ratio times as fast
        std::array<double, 5> recoverMs { 56.0187, 84.028, 112.0375, 224.075, 448.15 };
        double autoFastMs = 336.1125;   // Auto: gain to the store
        double autoSlowMs = 672.225;    // Auto: store to zero
        double storeFillMs = 403.335;   // Auto: store fills, plus the Catch time
    };

    struct Settings
    {
        double onsetDb = 0.0;           // shifts every threshold
        int grip = 3;                   // index into Tuning::ratio
        int catchTime = 2;              // index into Tuning::catchMs
        int recover = 0;                // index into Tuning::recoverMs; 5 = Auto
        double lift = 1.0;              // gain of the compressed path
        double level = 1.0;             // its fader
        double direct = 0.0;            // gain of the untouched input
        double keyGain = 1.0;           // gain of the key before the detector
        bool externalKey = false;
        bool paired = true;             // both channels get one gain
    };

    class Processor
    {
    public:
        explicit Processor (const Tuning& t = {}) : tuning (t) {}

        void prepare (double sampleRate)
        {
            rate = sampleRate > 0.0 ? sampleRate : 44100.0;
            glide = 1.0 - std::exp (-1.0 / (0.005 * rate));
            applyTimes();
            reset();
        }

        void reset()
        {
            env[0] = env[1] = {};
            settled = false;
        }

        void set (const Settings& s)
        {
            settings = s;
            settings.grip      = std::clamp (s.grip, 0, 5);
            settings.catchTime = std::clamp (s.catchTime, 0, 5);
            settings.recover   = std::clamp (s.recover, 0, 5);
            applyTimes();
        }

        // Gain reduction of the last sample in dB (>= 0), the deeper channel
        double reductionDb() const      { return std::max (env[0].gain, env[1].gain); }

        // One frame. right may be null (mono). keyLeft/keyRight are only read
        // with externalKey.
        void process (float& left, float* right, float keyLeft = 0.0f, float keyRight = 0.0f)
        {
            const double wantedWet = settings.lift * settings.level;

            if (settled)
            {
                wet += glide * (wantedWet - wet);
                dry += glide * (settings.direct - dry);
            }
            else
            {
                wet = wantedWet;
                dry = settings.direct;
                settled = true;
            }

            const double inL = finite (left), inR = right != nullptr ? finite (*right) : 0.0;
            double a = std::abs (inL), b = std::abs (inR);

            if (settings.externalKey)
            {
                a = std::abs (finite (keyLeft)) * settings.keyGain;
                b = std::abs (finite (keyRight)) * settings.keyGain;
            }

            // The gain of this frame comes from the frames before it. Paired:
            // every channel keeps its own envelope, the deeper one counts for both.
            const double deeper = reductionDb();
            left = (float) (inL * (toGain (settings.paired ? deeper : env[0].gain) * wet + dry));

            if (right != nullptr)
                *right = (float) (inR * (toGain (settings.paired ? deeper : env[1].gain) * wet + dry));

            follow (env[0], wanted (right == nullptr ? std::max (a, b) : a));
            follow (env[1], wanted (right == nullptr ? 0.0 : b));
        }

    private:
        struct Envelope { double gain = 0.0, store = 0.0; };   // both in dB of reduction

        static double finite (float v)          { return std::isfinite (v) ? (double) v : 0.0; }
        static double toGain (double reduction) { return reduction > 0.0 ? std::exp (-0.11512925464970229 * reduction) : 1.0; }

        double wanted (double peak) const
        {
            if (peak <= floorPeak)
                return 0.0;

            return (20.0 * std::log10 (peak) - thresholdDb) * slope;
        }

        // The loop aims past the wanted reduction by (ratio - 1) times the
        // distance to it (never below zero): a higher ratio falls faster, and a
        // way back that ends above zero keeps its speed until close to it.
        void follow (Envelope& e, double target) const
        {
            const double aim = std::max (0.0, target + loopGain * (target - e.gain));
            const bool automatic = settings.recover == autoRecover;
            const double store = automatic ? e.store : aim;

            e.store = automatic ? store + (aim > store ? fill : slowStep) * (aim - store) : 0.0;

            if (target > e.gain)
                e.gain += catchStep * (aim - e.gain);
            else
                e.gain += (automatic ? fastStep : recoverStep) * (std::max (store, aim) - e.gain);
        }

        double step (double ms) const           { return 1.0 - std::exp (-1000.0 / (ms * rate)); }

        void applyTimes()
        {
            const auto grip = (size_t) settings.grip;
            thresholdDb = tuning.threshold[grip] + settings.onsetDb;
            slope = 1.0 - 1.0 / tuning.ratio[grip];
            floorPeak = std::pow (10.0, thresholdDb / 20.0);

            loopGain = tuning.ratio[grip] - 1.0;

            // At most the whole distance in one sample (low sample rates)
            const auto catchMs = tuning.catchMs[(size_t) settings.catchTime];
            catchStep = std::min (step (catchMs), 1.0 / tuning.ratio[grip]);
            recoverStep = settings.recover < autoRecover ? step (tuning.recoverMs[(size_t) settings.recover]) : 0.0;
            fastStep = step (tuning.autoFastMs);
            slowStep = step (tuning.autoSlowMs);
            fill = step (tuning.storeFillMs + catchMs);
        }

        static constexpr int autoRecover = 5;

        Tuning tuning;
        Settings settings;
        Envelope env[2];
        double rate = 44100.0, glide = 1.0, wet = 1.0, dry = 0.0;
        double thresholdDb = -24.0, slope = 0.75, loopGain = 3.0, floorPeak = 0.0;
        double catchStep = 1.0, recoverStep = 1.0, fastStep = 1.0, slowStep = 1.0, fill = 0.0;
        bool settled = false;
    };
}
