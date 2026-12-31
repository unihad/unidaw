#pragma once

// Signal path of the built-in "Hit Shaper" (transient shaper) without engine
// or JUCE dependencies (the plugin in HitShaper.cpp wraps it).
//
//   in ─┬─ delay (lookahead) ───────────────────────── x gain ── out
//       └─ peak over a short window ─ two followers ─ gain in dB, smoothed
//
// There is no threshold: only ratios of levels count, so quiet and loud hits
// are shaped alike.
//   - rise: the peak against a follower that climbs slowly (Attack Length).
//     Large at the start of a hit, gone when the follower has caught up.
//   - tail: a follower that falls slowly against the peak. Zero while the
//     level holds, grows while a hit decays.
// Attack and Sustain weigh the two, each limited to rangeDb. A held tone has
// neither, so it passes unchanged. The gain is one for all channels, so the
// stereo image stays. It is averaged over the lookahead: it is in place on
// the first sample of a hit and never jumps.

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace dawd::hitshaper
{
    constexpr double rangeDb = 12.0;             // most that Attack or Sustain add or take
    constexpr double lookaheadSeconds = 0.0015;
    constexpr double windowSeconds = 0.0125;     // half a period of 40 Hz: the peak of a bass note stands still
    constexpr double riseFallSeconds = 0.030;    // the slow climber falls this fast, ready for the next hit
    constexpr double tailFallSeconds = 0.250;
    constexpr double silence = 1.0e-6;           // -120 dBFS

    struct Settings
    {
        double attack = 0, sustain = 0;          // -1..1
        double attackSeconds = 0.025;
        double outputDb = 0;
    };

    class Processor
    {
    public:
        static int latencySamples (double rate)  { return (int) std::lround (rate * lookaheadSeconds); }

        void prepare (double newRate, int numChannels)
        {
            rate = newRate;
            latency = latencySamples (rate);
            window = std::max (1, (int) std::lround (rate * windowSeconds));
            delay.assign ((size_t) numChannels, std::vector<float> ((size_t) latency, 0.0f));
            peaks.assign ((size_t) window + 1, {});
            gains.assign ((size_t) latency + 1, 0.0);
            reset();
        }

        void reset()
        {
            for (auto& d : delay)
                std::fill (d.begin(), d.end(), 0.0f);

            std::fill (gains.begin(), gains.end(), 0.0);
            head = count = delayPos = gainPos = 0;
            index = 0;
            climber = faller = silence;
            primed = false;
        }

        void process (float* const* data, int numChannels, int numSamples, const Settings& s)
        {
            const double climb = coefficient (s.attackSeconds), climbFall = coefficient (riseFallSeconds), fall = coefficient (tailFallSeconds);

            if (! primed)      // the Output level is there from the first sample
            {
                std::fill (gains.begin(), gains.end(), s.outputDb);
                primed = true;
            }

            for (int i = 0; i < numSamples; ++i)
            {
                double in = silence;

                for (int c = 0; c < numChannels; ++c)
                    in = std::max (in, (double) std::abs (data[c][i]));

                const double peak = slidingMax (in);
                climber += (peak - climber) * (peak > climber ? climb : climbFall);
                faller = peak >= faller ? peak : faller + (peak - faller) * fall;

                const double rise = std::clamp (20.0 * std::log10 (peak / climber), 0.0, rangeDb);
                const double tail = std::clamp (20.0 * std::log10 (faller / peak), 0.0, rangeDb);
                gains[(size_t) gainPos] = s.attack * rise + s.sustain * tail + s.outputDb;
                gainPos = gainPos + 1 == (int) gains.size() ? 0 : gainPos + 1;

                double sum = 0;

                for (double g : gains)
                    sum += g;

                const float gain = (float) std::pow (10.0, sum / (double) gains.size() / 20.0);

                for (int c = 0; c < numChannels; ++c)
                {
                    auto& held = delay[(size_t) c][(size_t) delayPos];
                    const float x = held;
                    held = data[c][i];
                    data[c][i] = x * gain;
                }

                delayPos = delayPos + 1 == latency ? 0 : delayPos + 1;
            }
        }

    private:
        double rate = 44100.0;
        int latency = 66, window = 551;
        std::vector<std::vector<float>> delay;
        std::vector<double> gains;                          // dB, the last latency + 1 samples
        std::vector<std::pair<long long, double>> peaks;    // ring, values falling from head
        int head = 0, count = 0, delayPos = 0, gainPos = 0;
        long long index = 0;
        double climber = silence, faller = silence;
        bool primed = false;

        double coefficient (double seconds) const           { return 1.0 - std::exp (-1.0 / (seconds * rate)); }

        // Largest value of the last `window` samples
        double slidingMax (double v)
        {
            const int size = (int) peaks.size();

            while (count > 0 && peaks[(size_t) ((head + count - 1) % size)].second <= v)
                --count;

            peaks[(size_t) ((head + count++) % size)] = { index, v };

            if (peaks[(size_t) head].first <= index - window)
            {
                head = (head + 1) % size;
                --count;
            }

            ++index;
            return peaks[(size_t) head].second;
        }
    };
}
