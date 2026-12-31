#pragma once

// Motion for the built-in filter effects, without engine or JUCE
// dependencies: one value per control block from a wave, random values, the
// level of the signal or its hits. It knows nothing of a filter; the effect
// multiplies the value with its own amounts.
//
//   wave      one cycle per pulse, starts at the bottom; 0..1
//   random    a new value per pulse, glides there; 0..1
//   follow    level of the signal above Threshold; 0..1
//   steps     a new random value per hit, glides there; 0..1
//   envelope  attack, decay, sustain, release per hit; sustain from -1 to 1
//
// Wave and random read the position in the song, so a render always sounds
// the same. A hit is a peak above Threshold after the level was clearly
// below.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace dawd::motion
{
    constexpr double pi = 3.14159265358979323846;

    enum class Source { wave, random, follow, steps, envelope };
    enum class Wave { sine, triangle, peak, rampUp, rampDown, trapezoid, square };

    struct Settings
    {
        Source source = Source::follow;
        Wave wave = Wave::sine;
        double swing = 0.0;                        // -1..1: first of two pulses 0.75..1.25 long
        double glide = 0.5;                        // 0..1, random and steps
        double threshDb = -20.0;                   // dBFS, peak
        double sensitivityDb = 24.0;               // follow: gain of the level above the threshold
        double attackMs = 100.0, decayMs = 100.0, releaseMs = 100.0;   // full way (follow: to about 98 %)
        double sustain = 1.0;                      // -1..1
    };

    // Measured numbers in one place
    struct Tuning
    {
        double timeFactor = 0.25;       // follow: time constant / displayed time
        double peakBase = 64.0;         // wave "peak": how sharp
        double leadSeconds = -0.003;    // below 0: the pattern runs behind the song
        double stepEdge = 0.004;        // shortest way to a random value (pulses)
        double glideMs = 1000.0;        // steps: way at full glide
        double glideDecades = 3.3;      // ... and how much faster without
        double hitRelease = 0.0134;     // seconds
        double rearmDb = 4.75;          // a hit ends this far below the threshold
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    // Random value 0..1, always the same one for the same number
    inline double randomValue (std::int64_t number)
    {
        auto x = (std::uint64_t) number + 0x9e3779b97f4a7c15ull;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
        x ^= x >> 31;
        return (double) (x >> 11) / (double) (1ull << 53);
    }

    // Height 0..1 of a wave at 0 <= u < 1
    inline double shapeOf (Wave wave, double u)
    {
        const double tri = 1.0 - std::abs (2.0 * u - 1.0);

        switch (wave)
        {
            case Wave::sine:       return 0.5 - 0.5 * std::cos (2.0 * pi * u);
            case Wave::triangle:   return tri;
            case Wave::peak:       return (std::pow (tuning().peakBase, tri) - 1.0) / (tuning().peakBase - 1.0);
            case Wave::rampUp:     return u;
            case Wave::rampDown:   return 1.0 - u;
            case Wave::trapezoid:  return std::clamp (u < 0.5 ? 4.0 * u : 3.0 - 4.0 * u, 0.0, 1.0);
            case Wave::square:     return u < 0.5 ? 1.0 : 0.0;
        }

        return 0.0;
    }

    // The same read from 256 points with straight lines between them: a jump
    // takes 1/256 of the cycle and ends on its place
    inline double waveAt (Wave wave, double u)
    {
        constexpr double points = 256.0;
        const double x = u * points, i = std::floor (x), f = x - i;
        const auto at = [&] (double k) { k = (k + 0.5) / points; return shapeOf (wave, k - std::floor (k)); };
        return at (i) + (at (i + 1.0) - at (i)) * f;
    }

    class Motion
    {
    public:
        void reset()
        {
            env = hitEnv = value = target = speed = level = 0.0;
            stage = Stage::idle;
            gate = false;
            hits = 0;
        }

        // One control block on. peak: highest sample of the block before;
        // pulses: place in the song at the end of this block.
        double advance (const Settings& s, double peak, double seconds, double pulses, double pulsesPerSecond)
        {
            const auto& t = tuning();
            const bool hit = detectHit (s, peak, seconds);

            switch (s.source)
            {
                case Source::wave:
                case Source::random:
                {
                    const double p = swung (s, pulses + pulsesPerSecond * t.leadSeconds), whole = std::floor (p), u = p - whole;

                    if (s.source == Source::wave)
                        return waveAt (s.wave, u);

                    const double a = randomValue ((std::int64_t) whole - 1), b = randomValue ((std::int64_t) whole);
                    return a + (b - a) * std::min (1.0, u / std::max (t.stepEdge, s.glide));
                }

                case Source::follow:
                {
                    const double open = std::clamp (gainOf (s.sensitivityDb) * (peak - gainOf (s.threshDb)), 0.0, 1.0);
                    const double tau = std::max (1.0e-5, (open > env ? s.attackMs : s.releaseMs) * 0.001 * t.timeFactor);
                    return env += (open - env) * (1.0 - std::exp (-seconds / tau));
                }

                case Source::steps:
                    if (hit)
                    {
                        target = randomValue (++hits);
                        speed = std::abs (target - value) / (0.001 * t.glideMs * std::pow (10.0, -t.glideDecades * (1.0 - std::clamp (s.glide, 0.0, 1.0))));
                    }

                    return value = towards (value, target, speed * seconds);

                case Source::envelope:
                    return advanceEnvelope (s, hit, seconds);
            }

            return 0.0;
        }

    private:
        enum class Stage { idle, attack, decay, release };

        static double gainOf (double db) { return std::pow (10.0, db / 20.0); }

        static double towards (double from, double to, double step) { return to > from ? std::min (to, from + step) : std::max (to, from - step); }

        // within each pair of pulses the first one is longer or shorter
        static double swung (const Settings& s, double pulses)
        {
            const double pair = std::floor (pulses / 2.0), in = pulses - 2.0 * pair, first = 1.0 + 0.25 * std::clamp (s.swing, -1.0, 1.0);
            return 2.0 * pair + (in < first ? in / first : 1.0 + (in - first) / (2.0 - first));
        }

        bool detectHit (const Settings& s, double peak, double seconds)
        {
            const double thresh = gainOf (s.threshDb);
            hitEnv = std::max (peak, hitEnv * std::exp (-seconds / tuning().hitRelease));

            if (gate)
            {
                gate = hitEnv >= thresh * gainOf (-tuning().rearmDb);
                return false;
            }

            return gate = hitEnv >= thresh;
        }

        // Straight lines, each over its full time
        double advanceEnvelope (const Settings& s, bool hit, double seconds)
        {
            const auto step = [seconds] (double way, double ms) { return way * seconds / std::max (1.0e-4, 0.001 * ms); };

            if (hit)
                stage = Stage::attack;

            if (! gate && (stage == Stage::attack || stage == Stage::decay))
            {
                stage = Stage::release;
                speed = std::abs (level);
            }

            if (stage == Stage::attack)
            {
                level = towards (level, 1.0, step (1.0, s.attackMs));

                if (level >= 1.0)
                    stage = Stage::decay;
            }
            else if (stage == Stage::decay)
            {
                level = towards (level, s.sustain, step (1.0 - s.sustain, s.decayMs));
            }
            else if (stage == Stage::release)
            {
                level = towards (level, 0.0, step (speed, s.releaseMs));

                if (level == 0.0)
                    stage = Stage::idle;
            }

            return level;
        }

        double env = 0.0, hitEnv = 0.0, value = 0.0, target = 0.0, speed = 0.0, level = 0.0;
        Stage stage = Stage::idle;
        bool gate = false;
        std::int64_t hits = 0;
    };
}
