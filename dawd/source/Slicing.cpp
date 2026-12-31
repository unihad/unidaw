#include "Slicing.h"

#include "DrumAnalysis.h"
#include "PitchCorrection.h"

#include <algorithm>
#include <cmath>

namespace dawd::slicing
{
    namespace
    {
        constexpr double minSlice = 0.03;   // seconds; shorter pieces go to the slice before

        float peakOf (const std::vector<float>& x, size_t a, size_t b)
        {
            float p = 0.0f;

            for (size_t i = a; i < std::min (b, x.size()); ++i)
                p = std::max (p, std::abs (x[i]));

            return p;
        }

        // Zero crossing nearest to t within 3 ms, so a slice starts without a click
        double toZeroCrossing (const std::vector<float>& x, double rate, double t)
        {
            const long n = (long) x.size(), at = std::lround (t * rate), reach = std::lround (0.003 * rate);

            for (long d = 0; d <= reach; ++d)
                for (long i : { at - d, at + d })
                    if (i >= 1 && i < n && (x[(size_t) i] == 0.0f || (x[(size_t) i - 1] < 0.0f) != (x[(size_t) i] < 0.0f)))
                        return (double) i / rate;

            return t;
        }

        double powerOf (const std::vector<float>& x, double rate, double from, double to)
        {
            const long a = std::max (0L, std::lround (from * rate)), b = std::min ((long) x.size(), std::lround (to * rate));
            double sum = 0.0;

            for (long i = a; i < b; ++i)
                sum += (double) x[(size_t) i] * x[(size_t) i];

            return b > a ? sum / (double) (b - a) : 0.0;
        }

        // Rise of the level at t: the loudest window right after it against the
        // 20 ms before; added = the power that came in
        struct Rise { double db = 0.0, added = 0.0; };

        Rise riseAt (const std::vector<float>& x, double rate, double t, double window)
        {
            const double before = powerOf (x, rate, t - 0.025, t - 0.005);
            double after = 0.0;

            for (double from = t - 0.002; from <= t + 0.013; from += 0.005)
                after = std::max (after, powerOf (x, rate, from, from + window));

            return { 10.0 * std::log10 ((after + 1.0e-12) / (before + 1.0e-12)), std::max (0.0, after - before) };
        }

        std::vector<drums::Onset> hitsIn (const std::vector<float>& mono, double rate, double sensitivity)
        {
            auto hits = drums::onsets (mono, rate);

            // The detector is logarithmic and also sees the waves in the tail of a
            // hit: a hit has to rise by some dB, and its new energy may lie only so
            // far below the loudest one. sensitivity 0 / 0.5 / 1: 8 / 5 / 2 dB rise,
            // 10 / 30 / 50 dB range
            const double sens = std::clamp (sensitivity, 0.0, 1.0), minRise = 8.0 - 6.0 * sens, range = 10.0 + 40.0 * sens;
            std::vector<float> highs (mono.size(), 0.0f);

            for (size_t i = 1; i < mono.size(); ++i)
                highs[i] = mono[i] - mono[i - 1];

            std::vector<Rise> low, high;
            double lowMost = 0.0, highMost = 0.0;

            for (auto& h : hits)
            {
                low.push_back (riseAt (mono, rate, h.time, 0.02));
                high.push_back (riseAt (highs, rate, h.time, 0.01));
                lowMost = std::max (lowMost, low.back().added);
                highMost = std::max (highMost, high.back().added);
            }

            const double floor = std::pow (10.0, -range / 10.0);
            size_t kept = 0;

            for (size_t i = 0; i < hits.size(); ++i)
                if ((low[i].db >= minRise && low[i].added >= floor * lowMost) || (high[i].db >= minRise && high[i].added >= floor * highMost))
                    hits[kept++] = { hits[i].time, std::max (low[i].added / std::max (1.0e-20, lowMost), high[i].added / std::max (1.0e-20, highMost)) };

            hits.resize (kept);
            return hits;
        }
    }

    std::vector<Slice> atTimes (const std::vector<float>& mono, double rate, const std::vector<double>& times)
    {
        const double length = (double) mono.size() / rate;
        std::vector<double> cuts;

        for (auto t : times)
        {
            t = t <= 0.0 ? 0.0 : toZeroCrossing (mono, rate, t);

            if (t < length - minSlice && (cuts.empty() || t - cuts.back() >= minSlice))
                cuts.push_back (t);
        }

        // A pickup before the first cut counts when it is louder than -40 dB
        // of the peak; silence is left out
        if (! cuts.empty() && cuts.front() >= minSlice
            && peakOf (mono, 0, (size_t) ((cuts.front() - 0.005) * rate)) > 0.01f * peakOf (mono, 0, mono.size()))
            cuts.insert (cuts.begin(), 0.0);

        std::vector<Slice> out;

        for (size_t i = 0; i < cuts.size(); ++i)
            out.push_back ({ cuts[i], i + 1 < cuts.size() ? cuts[i + 1] : length });

        return out;
    }

    std::vector<Slice> byOnsets (const std::vector<float>& mono, double rate, double sensitivity, int maxSlices, int& dropped)
    {
        auto hits = hitsIn (mono, rate, sensitivity);
        dropped = 0;

        // One place stays free for a pickup before the first hit
        if ((int) hits.size() > maxSlices - 1)
        {
            dropped = (int) hits.size() - (maxSlices - 1);
            std::sort (hits.begin(), hits.end(), [] (auto& a, auto& b) { return a.strength > b.strength; });
            hits.resize ((size_t) (maxSlices - 1));
            std::sort (hits.begin(), hits.end(), [] (auto& a, auto& b) { return a.time < b.time; });
        }

        // The detector points at the rise: 3 ms earlier keeps the attack whole
        std::vector<double> times;

        for (auto& h : hits)
            times.push_back (std::max (0.0, h.time - 0.003));

        return atTimes (mono, rate, times);
    }

    std::vector<Slice> byPitch (const std::vector<float>& mono, double rate, const std::vector<float>& mono16k)
    {
        const auto curve = pitchcorr::track (mono16k, 16000.0);
        const auto hits = hitsIn (mono, rate, 0.5);
        const int stable = (int) std::lround (0.04 / curve.hop), pause = (int) std::lround (0.06 / curve.hop);

        struct Part { double time, centre; };
        std::vector<Part> parts;

        // A run of frames on one pitch; it becomes a part once it held 40 ms
        // and lies on another pitch than the part before or behind a gap
        int runStart = 0, runLength = 0, lastVoiced = -1, gapBefore = 0;
        double sum = 0.0;

        for (int k = 0; k < (int) curve.midi.size(); ++k)
        {
            const double v = curve.midi[(size_t) k];

            if (v <= 0.0)
                continue;

            const int gap = k - lastVoiced - 1;
            lastVoiced = k;

            if (runLength == 0 || gap > 2 || std::abs (v - sum / runLength) > 0.6)
            {
                runStart = k;
                runLength = 0;
                sum = 0.0;
                gapBefore = gap;
            }

            sum += v;
            ++runLength;

            if (runLength != stable)
                continue;

            const double centre = sum / runLength;

            if (! parts.empty() && gapBefore < pause && std::abs (centre - parts.back().centre) <= 0.6)
                continue;

            // The tracker needs a window full of the new pitch: the change is
            // about 10 ms earlier. A hit close by says it more exactly (before
            // it, as the last note may ring on into this one)
            const double heard = runStart * curve.hop - 0.01;
            double t = heard, best = 1.0;

            for (auto& h : hits)
                if (h.time > heard - 0.06 && h.time < heard + 0.02 && std::abs (h.time - heard) < best)
                {
                    best = std::abs (h.time - heard);
                    t = h.time - 0.003;
                }

            parts.push_back ({ std::max (0.0, t), centre });
        }

        std::vector<double> times;

        for (auto& p : parts)
            times.push_back (p.time);

        auto slices = atTimes (mono, rate, times);

        // Note of each slice: median of the curve inside it
        for (auto& s : slices)
        {
            std::vector<float> in;

            for (auto k = (size_t) std::ceil (s.start / curve.hop); k < curve.midi.size() && (double) k * curve.hop < s.end; ++k)
                if (curve.midi[k] > 0.0f)
                    in.push_back (curve.midi[k]);

            if ((int) in.size() < stable)
                continue;

            std::nth_element (in.begin(), in.begin() + (long) in.size() / 2, in.end());
            s.pitch = std::clamp ((int) std::lround (in[in.size() / 2]), 0, 127);
        }

        return slices;
    }
}
