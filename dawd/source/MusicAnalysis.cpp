#include "MusicAnalysis.h"
#include "Progress.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <map>

namespace dawd::analysis
{
    namespace
    {
        constexpr double targetRate = 22050.0;

        // Onset analysis: 1024 window, 256 hop (~86 frames/s at 22 kHz)
        constexpr int onsetOrder = 10, onsetSize = 1 << onsetOrder, onsetHop = 256;
        // Chroma: 4096 window (5.4 Hz resolution at 22 kHz), 1024 hop
        constexpr int chromaOrder = 12, chromaSize = 1 << chromaOrder, chromaHop = 1024;

        // Subtract the moving average over +-half frames, negatives to 0,
        // then to standard deviation 1 — the onset envelope without level trend
        void detrendAndNormalise (std::vector<float>& v, int half)
        {
            const int n = (int) v.size();

            if (n == 0)
                return;

            std::vector<double> prefix ((size_t) n + 1, 0.0);

            for (int i = 0; i < n; ++i)
                prefix[(size_t) i + 1] = prefix[(size_t) i] + v[(size_t) i];

            std::vector<float> out ((size_t) n);

            for (int i = 0; i < n; ++i)
            {
                auto lo = std::max (0, i - half), hi = std::min (n, i + half + 1);
                auto mean = (prefix[(size_t) hi] - prefix[(size_t) lo]) / (hi - lo);
                out[(size_t) i] = (float) std::max (0.0, (double) v[(size_t) i] - mean);
            }

            double sq = 0.0;

            for (auto x : out)
                sq += (double) x * x;

            auto sd = std::sqrt (sq / n);

            if (sd > 1e-9)
                for (auto& x : out)
                    x = (float) (x / sd);

            v = std::move (out);
        }

        // Frame i is centred on sample i * hop (padded at the front with size/2
        // zeros) — frame time = i * hop / rate
        template <typename Fn>
        void forEachFrame (const MonoAudio& a, int order, int hop, Fn&& fn)
        {
            const int size = 1 << order;
            const auto n = (juce::int64) a.samples.size();
            juce::dsp::FFT fft (order);
            juce::dsp::WindowingFunction<float> window ((size_t) size, juce::dsp::WindowingFunction<float>::hann, false);
            std::vector<float> buf (2 * (size_t) size);

            for (juce::int64 centre = 0, i = 0; centre < n; centre += hop, ++i)
            {
                if (i % 256 == 0)
                    progress::at ((double) centre / (double) n);

                std::fill (buf.begin(), buf.end(), 0.0f);

                for (int k = 0; k < size; ++k)
                {
                    auto s = centre - size / 2 + k;

                    if (s >= 0 && s < n)
                        buf[(size_t) k] = a.samples[(size_t) s];
                }

                window.multiplyWithWindowingTable (buf.data(), (size_t) size);
                fft.performFrequencyOnlyForwardTransform (buf.data());
                fn ((int) i, buf.data());
            }
        }

        double median (std::vector<double> v)
        {
            if (v.empty())
                return 0.0;

            std::nth_element (v.begin(), v.begin() + (long) v.size() / 2, v.end());
            return v[v.size() / 2];
        }
    }

    MonoAudio loadMono (juce::AudioFormatReader& reader, juce::int64 start, juce::int64 length)
    {
        MonoAudio a;
        length = juce::jmin (length, reader.lengthInSamples - start);

        if (length <= 0 || reader.sampleRate <= 0.0)
            return a;

        const int factor = juce::jmax (1, (int) std::round (reader.sampleRate / targetRate));
        const int chans = (int) juce::jmax (1u, reader.numChannels);
        a.sampleRate = reader.sampleRate / factor;
        a.samples.reserve ((size_t) (length / factor + 1));

        constexpr int block = 1 << 16;
        juce::AudioBuffer<float> buf (chans, block);
        double acc = 0.0;
        int accN = 0;

        for (juce::int64 pos = 0; pos < length; pos += block)
        {
            progress::at ((double) pos / (double) length);
            auto n = (int) juce::jmin ((juce::int64) block, length - pos);
            buf.clear();
            reader.read (&buf, 0, n, start + pos, true, true);

            for (int i = 0; i < n; ++i)
            {
                float s = 0.0f;

                for (int c = 0; c < chans; ++c)
                    s += buf.getSample (c, i);

                // Mean over factor samples: coarse low-pass before dividing
                acc += s / chans;

                if (++accN == factor)
                {
                    a.samples.push_back ((float) (acc / factor));
                    acc = 0.0;
                    accN = 0;
                }
            }
        }

        return a;
    }

    Features computeFeatures (const MonoAudio& a)
    {
        Features f;

        if (a.samples.empty() || a.sampleRate <= 0.0)
            return f;

        f.duration = (double) a.samples.size() / a.sampleRate;
        f.fps = a.sampleRate / onsetHop;
        f.chromaFps = a.sampleRate / chromaHop;

        // Onsets: spectral flux over a filter bank in third-octave bands (40 Hz
        // to 8 kHz) with log1p compression, rises only; overall and bass up to
        // 150 Hz (kick, bass — for the downbeat). The bands give low
        // tones as much weight as high ones; linear bins or dB values
        // let quiet, broadband hi-hats outvote the kick
        {
            const int bins = onsetSize / 2 + 1;
            const double binHz = a.sampleRate / onsetSize;
            const double norm = onsetSize / 4.0;   // Hann: sine amplitude 1 -> size/4
            struct Band { int lo, hi; bool low, mid; };
            std::vector<Band> bands;

            for (double fc = 40.0; fc <= juce::jmin (8000.0, a.sampleRate * 0.45); fc *= std::pow (2.0, 1.0 / 3.0))
            {
                auto lo = juce::jmax (bands.empty() ? 1 : bands.back().hi, (int) std::floor (fc / std::pow (2.0, 1.0 / 6.0) / binHz));
                auto hi = juce::jmax (lo + 1, (int) std::ceil (fc * std::pow (2.0, 1.0 / 6.0) / binHz));

                if (hi > bins)
                    break;

                if (! bands.empty() && lo < bands.back().hi)
                    continue;

                bands.push_back ({ lo, hi, fc <= 150.0, fc >= 190.0 && fc <= 1050.0 });
            }

            const int numLow = (int) std::count_if (bands.begin(), bands.end(), [] (auto& b) { return b.low; });
            const int numMid = (int) std::count_if (bands.begin(), bands.end(), [] (auto& b) { return b.mid; });
            std::vector<float> prev (bands.size(), 0.0f), cur (bands.size());

            progress::part (0.0, 0.5, [&] { forEachFrame (a, onsetOrder, onsetHop, [&] (int i, const float* mag)
            {
                double flux = 0.0, low = 0.0, mid = 0.0;

                for (size_t k = 0; k < bands.size(); ++k)
                {
                    double sum = 0.0;

                    for (int b = bands[k].lo; b < bands[k].hi; ++b)
                        sum += mag[b] / norm;

                    cur[k] = (float) std::log1p (1000.0 * sum);
                    auto d = juce::jmax (0.0f, cur[k] - prev[k]);
                    flux += d;

                    if (bands[k].low)
                        low += d;

                    if (bands[k].mid)
                        mid += d;
                }

                // Frame 0 compares with silence: an entry at the start of the file
                // counts (with a cut in the middle of a sound a false onset,
                // which the grid discards again at the edge)
                juce::ignoreUnused (i);

                // Power in three wide bands (up to 250 Hz, up to 4 kHz,
                // above) — timbre per bar for the structure
                std::array<float, 3> be {};

                for (int b = 1; b < bins; ++b)
                {
                    auto hz = b * binHz;
                    auto pw = (mag[b] / norm) * (mag[b] / norm);
                    be[hz < 250.0 ? 0 : hz < 4000.0 ? 1 : 2] += (float) pw;
                }

                f.bandEnergy.push_back (be);
                f.onset.push_back ((float) (flux / (double) bands.size()));
                f.lowOnset.push_back ((float) (low / juce::jmax (1, numLow)));
                f.midOnset.push_back ((float) (mid / juce::jmax (1, numMid)));
                std::swap (prev, cur);
            }); });

            const int half = (int) std::round (f.fps * 0.5);
            detrendAndNormalise (f.onset, half);
            detrendAndNormalise (f.lowOnset, half);
        }

        // Chroma: magnitudes from 80 Hz to 5 kHz onto the nearest pitch class,
        // weighted by distance to the semitone centre; per frame to max 1
        {
            const double binHz = a.sampleRate / chromaSize;
            struct BinMap { int bin, pc; float weight; };
            std::vector<BinMap> map;

            // Pitch class and weight (distance to the semitone centre) of a frequency
            auto pitchClassOf = [] (double hz)
            {
                auto midi = 69.0 + 12.0 * std::log2 (hz / 440.0);
                auto nearest = std::round (midi);
                auto dev = midi - nearest;
                return std::pair<int, float> { ((int) nearest % 12 + 12) % 12, (float) std::exp (-0.5 * (dev / 0.25) * (dev / 0.25)) };
            };

            for (int b = (int) std::ceil (80.0 / binHz); b * binHz <= juce::jmin (5000.0, a.sampleRate * 0.45); ++b)
            {
                auto [pc, weight] = pitchClassOf (b * binHz);
                map.push_back ({ b, pc, weight });
            }

            struct Peak { double hz; float mag; };
            std::vector<Peak> peaks, fundamentals;

            progress::part (0.5, 1.0, [&] { forEachFrame (a, chromaOrder, chromaHop, [&] (int, const float* mag)
            {
                std::array<float, 12> c {};
                float top = 0.0f;

                for (auto& m : map)
                {
                    c[(size_t) m.pc] += mag[m.bin] * m.weight;
                    top = juce::jmax (top, mag[m.bin]);
                }

                // Key chroma: peaks above 2 % of the loudest; a peak
                // at h times (h 2..10, +-30 cent) a lower
                // fundamental peak counts for its pitch class. Otherwise
                // a tone rich in overtones (plucked, saw) pulls the key a
                // fifth up (3rd partial)
                std::array<float, 12> k {};
                peaks.clear();
                fundamentals.clear();

                for (auto& m : map)
                {
                    auto y0 = mag[m.bin - 1], y1 = mag[m.bin], y2 = mag[m.bin + 1];

                    if (y1 > y0 && y1 >= y2 && y1 > 0.02f * top && top > 1e-9f)
                    {
                        auto den = (double) y0 - 2.0 * y1 + y2;
                        peaks.push_back ({ (m.bin + (den != 0.0 ? 0.5 * (y0 - y2) / den : 0.0)) * binHz, y1 });
                    }
                }

                for (auto& p : peaks)
                {
                    auto home = p.hz;

                    for (auto& f0 : fundamentals)
                    {
                        auto ratio = p.hz / f0.hz;
                        auto h = std::round (ratio);

                        if (h >= 2.0 && h <= 10.0 && std::abs (1200.0 * std::log2 (ratio / h)) < 30.0)
                        {
                            home = f0.hz;
                            break;
                        }
                    }

                    if (home == p.hz)
                        fundamentals.push_back (p);

                    auto [pc, weight] = pitchClassOf (home);
                    k[(size_t) pc] += p.mag * weight;
                }

                f.keyChroma.push_back (k);

                auto mx = *std::max_element (c.begin(), c.end());
                f.chromaEnergy.push_back (std::accumulate (c.begin(), c.end(), 0.0f));

                if (mx > 1e-6f)
                    for (auto& x : c)
                        x /= mx;

                f.chroma.push_back (c);
            }); });
        }

        return f;
    }

    TempoResult detectTempo (const Features& f)
    {
        TempoResult r;
        const auto& onset = f.onset;
        const int n = (int) onset.size();

        if (f.fps <= 0.0 || f.duration < 4.0 || n < 8)
            return r;

        // No pulse, no tempo: it needs clear onsets (peaks above
        // one standard deviation), at least 4 and about one per 5 s —
        // otherwise tracking would find false beats in a held tone
        int clear = 0;

        for (int i = 1; i + 1 < n; ++i)
            if (onset[(size_t) i] > 1.0f && onset[(size_t) i] >= onset[(size_t) i - 1] && onset[(size_t) i] > onset[(size_t) i + 1])
                ++clear;

        if (clear < juce::jmax (4, (int) (f.duration * 0.2)))
            return r;

        // 1. Tempo: autocorrelation of the onset envelope, 40..240 BPM,
        //    weighted around 120 BPM (log-normal, one octave spread) — so
        //    with equally good candidates the usual tempo wins
        const int minLag = juce::jmax (1, (int) std::floor (f.fps * 60.0 / 240.0));
        const int maxLag = juce::jmin (n / 2, (int) std::ceil (f.fps * 60.0 / 40.0));

        if (maxLag <= minLag + 2)
            return r;

        std::vector<double> weighted ((size_t) maxLag + 2, 0.0);

        for (int lag = minLag; lag <= maxLag + 1 && lag < n; ++lag)
        {
            progress::check();
            double s = 0.0;

            for (int i = 0; i + lag < n; ++i)
                s += (double) onset[(size_t) i] * onset[(size_t) (i + lag)];

            s /= (n - lag);
            auto bpm = 60.0 * f.fps / lag;
            auto oct = std::log2 (bpm / 120.0);
            weighted[(size_t) lag] = s * std::exp (-0.5 * oct * oct);
        }

        struct Peak { double lag, score; };
        std::vector<Peak> peaks;

        for (int lag = minLag + 1; lag < maxLag; ++lag)
        {
            auto a = weighted[(size_t) lag - 1], b = weighted[(size_t) lag], c = weighted[(size_t) lag + 1];

            if (b > 0.0 && b >= a && b >= c)
            {
                // Parabola through three points: lag with fractional part
                auto denom = a - 2.0 * b + c;
                auto off = std::abs (denom) > 1e-12 ? juce::jlimit (-0.5, 0.5, 0.5 * (a - c) / denom) : 0.0;
                peaks.push_back ({ lag + off, b });
            }
        }

        if (peaks.empty())
            return r;

        std::sort (peaks.begin(), peaks.end(), [] (auto& x, auto& y) { return x.score > y.score; });

        for (auto& p : peaks)
        {
            auto bpm = 60.0 * f.fps / p.lag;
            bool distinct = true;

            for (auto& c : r.candidates)
                distinct = distinct && std::abs (c.bpm - bpm) / bpm > 0.04;

            if (distinct)
                r.candidates.push_back ({ bpm, p.score / peaks.front().score });

            if (r.candidates.size() == 3)
                break;
        }

        // 1b. Bar probe: the pattern repeats per bar (1.2-4.6 s). If
        //     this distance is not a whole multiple of the beat, the
        //     candidate was a rhythm (dotted eighths of syncopated chords
        //     without drums: 86.5 instead of 130 BPM), not the pulse — then one
        //     bar = 4 (or 3) beats (field test 1h: intro without drums)
        double period = peaks.front().lag;
        {
            auto raw = [&] (int lag)
            {
                double s = 0.0;

                for (int i = 0; i + lag < n; ++i)
                    s += (double) onset[(size_t) i] * onset[(size_t) (i + lag)];

                return s / (n - lag);
            };

            const int lo = (int) std::ceil (1.2 * f.fps), hi = juce::jmin (n / 2, (int) std::floor (4.6 * f.fps));
            int bar = -1;
            double barAc = 0.0;

            for (int lag = lo; lag <= hi; ++lag)
                if (auto s = raw (lag); s > barAc)
                    barAc = s, bar = lag;

            if (bar > lo && bar < hi)
            {
                const double a = raw (bar - 1), c = raw (bar + 1), den = a - 2.0 * barAc + c;
                const double barLag = bar + (std::abs (den) > 1e-12 ? juce::jlimit (-0.5, 0.5, 0.5 * (a - c) / den) : 0.0);
                const double ratio = barLag / period;

                if (std::abs (ratio - std::round (ratio)) > 0.1 && barAc >= raw ((int) std::round (period)))
                {
                    double best = 0.0;
                    int bestK = 0;

                    // Also two bars (8 or 6 beats): in 15-s windows of a
                    // reference song the repetition was at 3.68 s = 2 bars,
                    // 4 and 3 beats gave 60/45 BPM, the window stayed at
                    // 87 instead of 130 BPM. Only a rhythmic ratio to the
                    // old candidate (dotted: 3:2, 4:3 and the reverse) counts —
                    // otherwise a window with 130.4 BPM jumped to 148 BPM
                    const double oldLag = period;

                    for (int k : { 4, 3, 8, 6 })
                    {
                        const double lag = barLag / k;
                        const int li = (int) std::round (lag);

                        const double bpm = 60.0 * f.fps / lag;   // usual range (a freely played part otherwise hit 58 BPM)
                        const double q = oldLag / lag;
                        bool rhythmic = false;

                        for (double rq : { 1.5, 4.0 / 3.0, 2.0 / 3.0, 0.75 })
                            rhythmic = rhythmic || std::abs (q / rq - 1.0) < 0.04;

                        if (rhythmic && bpm >= 80.0 && bpm <= 180.0 && li > minLag && li < maxLag && weighted[(size_t) li] > 1.25 * best)
                            best = weighted[(size_t) li], period = lag, bestK = k;
                    }

                    if (best > 0.0)
                    {
                        r.fromBars = true;
                        r.fromBarsBeats = bestK > 4 ? bestK / 2 : bestK;   // two bars: 8 = 2 x 4, 6 = 2 x 3
                        r.candidates.insert (r.candidates.begin(), { 60.0 * f.fps / period, best / peaks.front().score });
                    }
                    else
                        period = peaks.front().lag;
                }
            }
        }

        // 2. Beats: dynamic programming (Ellis 2007) — every beat
        //    lies on an onset and about one period after the previous one
        std::vector<double> local;
        std::vector<int> frames;

        auto track = [&] (double period)
        {
            progress::check();
            local.assign ((size_t) n, 0.0);
            const int w = (int) std::round (period);

            for (int i = 0; i < n; ++i)
            {
                double s = 0.0;

                for (int k = -w; k <= w; ++k)
                    if (i + k >= 0 && i + k < n)
                    {
                        auto z = k * 32.0 / period;
                        s += onset[(size_t) (i + k)] * std::exp (-0.5 * z * z);
                    }

                local[(size_t) i] = s;
            }

            constexpr double tightness = 100.0;
            std::vector<double> cum ((size_t) n, 0.0);
            std::vector<int> back ((size_t) n, -1);
            const int lo = (int) std::round (2.0 * period), hi = juce::jmax (1, (int) std::round (period / 2.0));

            for (int t = 0; t < n; ++t)
            {
                double best = 0.0;
                int arg = -1;

                for (int p = juce::jmax (0, t - lo); p <= t - hi; ++p)
                {
                    auto g = std::log ((t - p) / period);
                    auto s = cum[(size_t) p] - tightness * g * g;

                    if (arg < 0 || s > best)
                    {
                        best = s;
                        arg = p;
                    }
                }

                if (arg >= 0 && best > 0.0)
                {
                    cum[(size_t) t] = local[(size_t) t] + best;
                    back[(size_t) t] = arg;
                }
                else
                    cum[(size_t) t] = local[(size_t) t];
            }

            // Last beat: the latest local peak of cum above
            // half the median of all peaks
            std::vector<double> peakVals;

            for (int t = 1; t + 1 < n; ++t)
                if (cum[(size_t) t] > cum[(size_t) t - 1] && cum[(size_t) t] >= cum[(size_t) t + 1])
                    peakVals.push_back (cum[(size_t) t]);

            const double thresh = 0.5 * median (peakVals);
            int last = -1;

            for (int t = n - 2; t >= 1 && last < 0; --t)
                if (cum[(size_t) t] > cum[(size_t) t - 1] && cum[(size_t) t] >= cum[(size_t) t + 1] && cum[(size_t) t] >= thresh)
                    last = t;

            frames.clear();

            for (int t = last; t >= 0; t = back[(size_t) t])
                frames.push_back (t);

            std::reverse (frames.begin(), frames.end());

            // Remove weak beats at the edge (silence, tail)
            double rms = 0.0;

            for (auto v : local)
                rms += v * v;

            rms = std::sqrt (rms / n);

            while (! frames.empty() && local[(size_t) frames.front()] < 0.5 * rms)
                frames.erase (frames.begin());

            while (! frames.empty() && local[(size_t) frames.back()] < 0.5 * rms)
                frames.pop_back();
        };

        track (period);

        if (frames.size() < 4)
            return r;

        // First the edge distances: if the first/last distance (per
        // period) deviates by more than 12 %, the edge beat goes — it would
        // otherwise pull the regression along for short ranges
        auto gapOff = [&] (int a, int b)
        {
            auto gap = (double) (b - a);
            auto k = juce::jmax (1.0, std::round (gap / period));
            return std::abs (gap / k - period) / period;
        };

        while (frames.size() >= 4)
        {
            if (gapOff (frames[frames.size() - 2], frames.back()) > 0.12)
                frames.pop_back();
            else if (gapOff (frames[0], frames[1]) > 0.12)
                frames.erase (frames.begin());
            else
                break;
        }

        std::vector<int> idx;
        double slope = 0.0, icept = 0.0;

        auto fit = [&]
        {
            idx.assign (1, 0);

            for (size_t i = 1; i < frames.size(); ++i)
                idx.push_back (idx.back() + juce::jmax (1, (int) std::round ((frames[i] - frames[i - 1]) / period)));

            const double nIdx = (double) idx.size();
            double sx = 0, sy = 0, sxx = 0, sxy = 0;

            for (size_t i = 0; i < frames.size(); ++i)
            {
                double x = idx[i], y = frames[i] / f.fps;
                sx += x; sy += y; sxx += x * x; sxy += x * y;
            }

            slope = (nIdx * sxy - sx * sy) / (nIdx * sxx - sx * sx);
            icept = (sy - slope * sx) / nIdx;
        };

        auto residual = [&] (size_t i) { return std::abs (frames[i] / f.fps - (icept + slope * idx[i])); };

        for (fit(); frames.size() >= 4 && slope > 0.0;)
        {
            auto rFirst = residual (0), rLast = residual (frames.size() - 1);

            if (juce::jmax (rFirst, rLast) <= 0.2 * slope)
                break;

            if (rLast >= rFirst)
                frames.pop_back();
            else
                frames.erase (frames.begin());

            fit();
        }

        if (frames.size() < 4 || ! (slope > 0.0))
            return r;

        // 3a. If the beats wander (> 40 ms) although almost all entries lie on
        //     a straight 16th grid, the tracking followed
        //     syncopated hits (field test 1h: intro without drums,
        //     drift 119 ms, the agent thought it was played freely). Then
        //     the straight grid applies: period and phase matching the
        //     entries, the beat on the 16th that lies closest to the tracked
        //     beats.
        {
            double drift = 0.0;

            for (size_t i = 0; i < frames.size(); ++i)
                drift = juce::jmax (drift, residual (i));

            std::vector<std::pair<double, double>> pk;   // frame, strength

            for (int i = 1; i + 1 < n; ++i)
                if (onset[(size_t) i] > 1.0f && onset[(size_t) i] >= onset[(size_t) i - 1] && onset[(size_t) i] > onset[(size_t) i + 1])
                    pk.push_back ({ (double) i, (double) onset[(size_t) i] });

            if (drift > 0.04 && pk.size() >= 8)
            {
                const double sigma = 0.015 * f.fps, near = 0.025 * f.fps;
                double total = 0.0, bestScore = -1.0, bestP = period, bestPhase = 0.0;

                for (auto& [fr, s] : pk)
                    total += s;

                auto distTo = [] (double x, double phase, double step)
                {
                    const double u = std::fmod (x - phase, step);
                    const double v = u < 0.0 ? u + step : u;
                    return juce::jmin (v, step - v);
                };

                for (double P = 0.97 * period; P <= 1.03 * period; P += 0.001 * period)
                    for (double ph = 0.0; ph < P / 4.0; ph += 0.25)
                    {
                        double sc = 0.0;

                        for (auto& [fr, s] : pk)
                        {
                            const double d = distTo (fr, ph, P / 4.0) / sigma;
                            sc += s * std::exp (-0.5 * d * d);
                        }

                        if (sc > bestScore)
                            bestScore = sc, bestP = P, bestPhase = ph;
                    }

                double onGrid = 0.0;

                for (auto& [fr, s] : pk)
                    onGrid += distTo (fr, bestPhase, bestP / 4.0) <= near ? s : 0.0;

                if (onGrid >= 0.7 * total)
                {
                    // Beat phase: the 16th on which most tracked beats lie
                    double beatPhase = bestPhase;
                    int most = -1;

                    for (int j = 0; j < 4; ++j)
                    {
                        int cnt = 0;

                        for (auto fr : frames)
                            cnt += distTo (fr, bestPhase + j * bestP / 4.0, bestP) <= bestP / 8.0 ? 1 : 0;

                        if (cnt > most)
                            most = cnt, beatPhase = bestPhase + j * bestP / 4.0;
                    }

                    const double from = frames.front() - bestP / 2.0, to = frames.back() + bestP / 2.0;
                    std::vector<int> straight;

                    for (double x = beatPhase; x < n; x += bestP)
                        if (x >= from && x <= to && x >= 0.0)
                            straight.push_back ((int) std::round (x));

                    // only if most tracked beats lie on this 16th —
                    // otherwise the beat phase is open and the tracking stays
                    if (straight.size() >= 4 && most >= 0.4 * (double) frames.size())
                    {
                        frames = straight;
                        period = bestP;
                        fit();
                        r.straightened = true;
                    }
                }
            }
        }

        // 3a'. If only single beats wander while almost all (>= 85 %) lie on
        //     a straight line (+-20 ms), the tracking followed syncopated
        //     hits in one part — the source itself is straight (own
        //     render from quantized MIDI, field test 3: 108 BPM, drift
        //     59-99 ms in the 4-bar part without drums; 3a did not apply because
        //     held sounds give many onset peaks next to the 16th
        //     grid). Then the line through these beats applies. Freely played
        //     material and wrong tempos were at most 72 % in the
        //     counter-check (152 measurements).
        if (! r.straightened && frames.size() >= 8)
        {
            double drift = 0.0;

            for (size_t i = 0; i < frames.size(); ++i)
                drift = juce::jmax (drift, residual (i));

            if (drift > 0.04)
            {
                double sx = 0, sy = 0, sxx = 0, sxy = 0;
                int m = 0;

                for (size_t i = 0; i < frames.size(); ++i)
                    if (residual (i) <= 0.02)
                    {
                        const double x = idx[i], y = frames[i] / f.fps;
                        sx += x; sy += y; sxx += x * x; sxy += x * y;
                        ++m;
                    }

                if (m >= 0.85 * (double) frames.size() && m * sxx - sx * sx > 0.0)
                {
                    const double sl = (m * sxy - sx * sy) / (m * sxx - sx * sx), ic = (sy - sl * sx) / m;
                    int onLine = 0;

                    for (size_t i = 0; i < frames.size(); ++i)
                        onLine += std::abs (frames[i] / f.fps - (ic + sl * idx[i])) <= 0.02 ? 1 : 0;

                    if (sl > 0.0 && onLine >= 0.85 * (double) frames.size())
                    {
                        std::vector<int> straight;

                        for (int k = idx.front(); k <= idx.back(); ++k)
                            if (auto fr = (int) std::round ((ic + sl * k) * f.fps); fr >= 0 && fr < n)
                                straight.push_back (fr);

                        if (straight.size() >= 4)
                        {
                            frames = straight;
                            period = sl * f.fps;
                            fit();
                            r.snapped = true;
                        }
                    }
                }
            }
        }

        // 3b. Half a count off? Kick and bass on "and"
        //     (syncopated) pull the tracking onto the offbeats (field test
        //     1c: downbeat and groove grid were an eighth off).
        //     Hats/tambourine stress the quarters, harmonies change on the
        //     beat — measure both at the beats and shifted by half a
        //     period; if the shifted position is clearly better, the grid
        //     moves there
        {
            const int half = (int) std::round (slope * f.fps / 2.0);
            const int nb0 = (int) frames.size();
            std::vector<double> hi ((size_t) n, 0.0);
            double hiMean = 0.0;

            for (int i = 1; i < n && i < (int) f.bandEnergy.size(); ++i)
            {
                hi[(size_t) i] = juce::jmax (0.0, (double) f.bandEnergy[(size_t) i][2] - (double) f.bandEnergy[(size_t) i - 1][2]);
                hiMean += hi[(size_t) i] / n;
            }

            auto peakNear = [&] (const std::vector<double>& v, int fr)
            {
                double m = 0.0;

                for (int k = -2; k <= 2; ++k)
                    if (fr + k >= 0 && fr + k < (int) v.size())
                        m = juce::jmax (m, v[(size_t) (fr + k)]);

                return m;
            };

            // Chroma change over windows of one period each from the grid points
            auto changeAt = [&] (int shift)
            {
                double sum = 0.0;
                int cnt = 0;

                for (int i = 1; i < nb0 && ! f.chroma.empty(); ++i)
                {
                    auto window = [&] (int fr)
                    {
                        std::array<double, 12> c {};
                        auto c0 = juce::jlimit (0, (int) f.chroma.size() - 1, (int) std::round ((fr + shift) / f.fps * f.chromaFps));
                        auto c1 = juce::jlimit (c0 + 1, (int) f.chroma.size(), (int) std::round ((fr + shift + slope * f.fps) / f.fps * f.chromaFps));

                        for (int k = c0; k < c1; ++k)
                            for (size_t q = 0; q < 12; ++q)
                                c[q] += f.chroma[(size_t) k][q];

                        return c;
                    };

                    auto a = window (frames[(size_t) i - 1]), b = window (frames[(size_t) i]);
                    double dot = 0, na = 0, nb2 = 0;

                    for (size_t q = 0; q < 12; ++q)
                        dot += a[q] * b[q], na += a[q] * a[q], nb2 += b[q] * b[q];

                    if (na > 0 && nb2 > 0)
                        sum += 1.0 - dot / std::sqrt (na * nb2), ++cnt;
                }

                return cnt > 0 ? sum / cnt : 0.0;
            };

            double hiOn = 0.0, hiOff = 0.0;

            for (auto fr : frames)
            {
                hiOn += peakNear (hi, fr);
                hiOff += peakNear (hi, fr + half);
            }

            auto rel = [] (double on, double off) { return on + off > 1e-12 ? (off - on) / (off + on) : 0.0; };
            const double hiVote = hiMean > 1e-12 ? rel (hiOn, hiOff) : 0.0;
            const double chVote = rel (changeAt (0), changeAt (half));

            // Backbeat: the snare on 2 and 4 makes every second beat
            // stronger than the one between in the band 200 Hz - 1 kHz
            // (snare body; kick and bass lie below). If this slope lies on
            // the in-between eighths, the grid sits half a count
            // off (chorus mix field test 1l: kick and bass on almost all
            // eighths, vocals — hats and chord changes did not decide)
            double backVote = 0.0;
            {
                const std::vector<double> mid (f.midOnset.begin(), f.midOnset.end());
                double sum[2][2] = {};   // [on the beat / between][even / odd beat]
                int cnt[2][2] = {};

                for (size_t i = 0; i < frames.size(); ++i)
                {
                    const int p = idx[i] % 2;
                    sum[0][p] += peakNear (mid, frames[i]);
                    sum[1][p] += peakNear (mid, frames[i] + half);
                    ++cnt[0][p];
                    ++cnt[1][p];
                }

                if (cnt[0][0] > 0 && cnt[0][1] > 0)
                {
                    double m[2][2], mean = 0.0;

                    for (int a = 0; a < 2; ++a)
                        for (int p = 0; p < 2; ++p)
                            mean += (m[a][p] = sum[a][p] / cnt[a][p]) / 4.0;

                    if (mean > 1e-9)
                        backVote = juce::jlimit (-1.0, 1.0, (std::abs (m[1][0] - m[1][1]) - std::abs (m[0][0] - m[0][1])) / mean);
                }
            }

            r.offbeatVote = hiVote + chVote + backVote;
            r.backbeatVote = backVote;

            // Veto against shifting (field test 2 remix-1, house: kick
            // on all quarters, clap on 2/4, open hats and bass on
            // "and" — the hats pulled the grid onto the offbeats): a
            // clear backbeat on the current beats (<= -0.2)
            // or a kick on every beat without lows between them (onset
            // up to 150 Hz half a period off < 35 % — drum stem of the
            // remix 3-17 %) keeps the grid, as long as no backbeat speaks for
            // the shift. In the counter-check (152 measurements) no
            // shift came from such a situation
            {
                const std::vector<double> lowv (f.lowOnset.begin(), f.lowOnset.end());
                double lowOn = 0.0, lowOff = 0.0;

                for (auto fr : frames)
                {
                    lowOn += peakNear (lowv, fr);
                    lowOff += peakNear (lowv, fr + half);
                }

                r.phaseKept = r.offbeatVote > 0.3
                              && (backVote <= -0.2 || (lowOn > 1e-9 && lowOff < 0.35 * lowOn && backVote < 0.2));
            }

            if (r.offbeatVote > 0.3 && ! r.phaseKept)
            {
                for (auto& fr : frames)
                    fr += half;

                while (! frames.empty() && frames.back() >= n)
                    frames.pop_back();

                if (frames.size() < 4)
                    return r;

                fit();
                r.phaseShifted = true;
            }

            // Without backbeat (no snare: intro without drums) and with almost as
            // strong entries on "and" as on the beat, the
            // beat phase is barely defined in the signal — the features
            // differ by 10-25 % or contradict each other
            // (reference song from run 1l: intro 0-18.5 s half a count
            // off, without a note). Decision 2026-10-29: then
            // report — no backbeat (|backVote| < 0.15), on the half
            // count at least 60 % of the onset of the beats and no
            // drums: in the band 250 Hz - 4 kHz less than 6 % of the
            // power comes from rises (held sounds; intro 0.044-0.048,
            // mixes and stems with drums from 0.069 — without this condition
            // 7 of 34 windows of the drum stem and 6 of 23 whole songs also reported)
            {
                double on = 0.0, off = 0.0, level = 0.0, rise = 0.0;

                for (auto fr : frames)
                {
                    on += peakNear (local, fr);
                    off += peakNear (local, fr + half);
                }

                for (size_t i = 1; i < f.bandEnergy.size(); ++i)
                {
                    level += f.bandEnergy[i][1];
                    rise += juce::jmax (0.0f, f.bandEnergy[i][1] - f.bandEnergy[i - 1][1]);
                }

                r.phaseUncertain = std::abs (backVote) < 0.15 && on > 1e-12 && off >= 0.6 * on
                                   && level > 1e-12 && rise < 0.06 * level;
            }
        }

        r.bpm = 60.0 / slope;

        for (size_t i = 0; i < frames.size(); ++i)
        {
            r.beats.push_back (frames[i] / f.fps);
            r.maxDriftMs = juce::jmax (r.maxDriftMs, residual (i) * 1000.0);
        }

        // Confidence: how far the beat frames lie above the mean
        double atBeats = 0.0, overall = std::accumulate (local.begin(), local.end(), 0.0) / n;

        for (auto fr : frames)
            atBeats += local[(size_t) fr];

        atBeats /= (double) frames.size();
        r.confidence = overall > 1e-9 ? juce::jlimit (0.0, 1.0, 1.0 - overall / atBeats) : 0.0;

        // 4. Bar: per beat bass onset and harmony change (chroma against the
        //    previous beat), as z-values; the bar phase with the strongest
        //    mean is the one — 3/4 or 4/4 bar by the clearer
        //    pattern, 4/4 when in doubt
        const size_t nb = frames.size();
        std::vector<double> low (nb, 0.0), change (nb, 0.0);
        std::vector<std::array<float, 12>> chromaAt (nb);

        for (size_t i = 0; i < nb; ++i)
        {
            for (int k = -2; k <= 2; ++k)
                if (frames[i] + k >= 0 && frames[i] + k < n)
                    low[i] = juce::jmax (low[i], (double) f.lowOnset[(size_t) (frames[i] + k)]);

            if (! f.chroma.empty())
            {
                auto t0 = r.beats[i], t1 = i + 1 < nb ? r.beats[i + 1] : t0 + slope;
                auto c0 = juce::jlimit (0, (int) f.chroma.size() - 1, (int) std::round (t0 * f.chromaFps));
                auto c1 = juce::jlimit (c0 + 1, (int) f.chroma.size(), (int) std::round (t1 * f.chromaFps));
                std::array<float, 12> c {};

                for (int k = c0; k < c1; ++k)
                    for (size_t p = 0; p < 12; ++p)
                        c[p] += f.chroma[(size_t) k][p];

                chromaAt[i] = c;
            }

            if (i > 0)
            {
                double dot = 0, na = 0, nb2 = 0;

                for (size_t p = 0; p < 12; ++p)
                {
                    dot += chromaAt[i][p] * chromaAt[i - 1][p];
                    na += chromaAt[i][p] * chromaAt[i][p];
                    nb2 += chromaAt[i - 1][p] * chromaAt[i - 1][p];
                }

                change[i] = na > 0 && nb2 > 0 ? 1.0 - dot / std::sqrt (na * nb2) : 0.0;
            }
        }

        // Spread at least 40 % of the mean: a feature that stays almost
        // the same from beat to beat (kick on all eighths without snare)
        // carries no bar information — otherwise the z-value inflates remainders.
        // At 130 BPM a bar is exactly 159 onset frames long; where the
        // hit lies within the frame then repeats per bar, and the
        // kick strength therefore varied by 18 % bar by bar — as a z-value
        // this outvoted the chord changes (downbeat two beats
        // off)
        auto zscore = [] (std::vector<double>& v)
        {
            double m = std::accumulate (v.begin(), v.end(), 0.0) / (double) v.size(), sq = 0.0;

            for (auto x : v)
                sq += (x - m) * (x - m);

            auto sd = juce::jmax (std::sqrt (sq / (double) v.size()), 0.4 * std::abs (m));

            for (auto& x : v)
                x = sd > 1e-9 ? (x - m) / sd : 0.0;
        };

        zscore (low);
        zscore (change);

        struct Meter { int beats; int phase; double score; };
        auto bestPhase = [&] (int m)
        {
            Meter best { m, 0, -1e9 };

            for (int ph = 0; ph < m; ++ph)
            {
                double on = 0, off = 0;
                int nOn = 0, nOff = 0;

                for (size_t i = 0; i < nb; ++i)
                {
                    auto s = low[i] + change[i];

                    if (((idx[i] - ph) % m + m) % m == 0) { on += s; ++nOn; }
                    else { off += s; ++nOff; }
                }

                if (nOn > 0 && nOff > 0 && on / nOn - off / nOff > best.score)
                    best = { m, ph, on / nOn - off / nOff };
            }

            return best;
        };

        auto m4 = bestPhase (4), m3 = bestPhase (3);
        auto meter = m3.score > 1.25 * m4.score && m3.score > 0.3 ? m3 : m4;
        r.beatsPerBar = meter.beats;
        r.meterConfidence = juce::jlimit (0.0, 1.0, meter.score / 1.5);

        for (size_t i = 0; i < nb; ++i)
            if (((idx[i] - meter.phase) % meter.beats + meter.beats) % meter.beats == 0)
                r.downbeats.push_back (r.beats[i]);

        r.valid = true;
        return r;
    }

    // ── Tempo curve ──────────────────────────────────────────────────────
    // 1. Tempo over time: autocorrelation of the onsets in 8-s windows, each
    //    window also stretched as if the tempo rose or fell inside it (a ramp
    //    otherwise smears the peak); the best continuous path wins.
    // 2. Beats along this path (Ellis, the period differs per frame).
    // 3. Time warped so that these beats are even: detectTempo then finds beat
    //    phase, meter and downbeat with all its checks, as on a steady source.
    // 4. Few straight pieces (linear in beats) through the beats, corners on
    //    downbeats.
    // The curve only counts where its beats hit onsets that the best straight
    // grid misses — syncopation and beats that wander in a part without drums
    // must not turn a steady song into a ramp.
    namespace
    {
        constexpr double curveHop = 0.5;       // seconds between two windows
        constexpr double curveWindow = 8.0;
        const double tempoStep = std::log (1.015);

        // Tempo (BPM) per window
        std::vector<double> tempoPath (const std::vector<float>& onset, double fps)
        {
            const int n = (int) onset.size(), half = (int) (curveWindow / 2.0 * fps), size = 2 * half + 1;
            const int numWindows = (int) std::ceil (n / (curveHop * fps));
            static const double slopes[] = { -0.06, -0.045, -0.03, -0.02, -0.01, 0.0, 0.01, 0.02, 0.03, 0.045, 0.06 };   // share per second
            std::vector<double> lags, weight;

            for (double v = std::log (40.0); v < std::log (240.0); v += tempoStep)
            {
                const double oct = (v - std::log (120.0)) / std::log (2.0);
                lags.push_back (60.0 * fps / std::exp (v));
                weight.push_back (std::exp (-0.5 * oct * oct));
            }

            const int numTempos = (int) lags.size(), maxLag = (int) (2.0 * lags.front()) + 2;
            std::vector<double> window ((size_t) size);
            double mean = 0.0, windowPower = 0.0;

            for (int k = 0; k < size; ++k)
            {
                const double z = (k - half) / (fps * curveWindow / 4.0);
                window[(size_t) k] = std::exp (-0.5 * z * z);
                windowPower += window[(size_t) k] * window[(size_t) k];
            }

            for (auto x : onset)
                mean += (double) x * x / n;

            const double norm = juce::jmax (1.0e-9, mean * windowPower);
            std::vector<std::vector<double>> score ((size_t) numWindows, std::vector<double> ((size_t) numTempos, 0.0)), slope = score;
            std::vector<float> x ((size_t) size);
            std::vector<double> ac ((size_t) maxLag + 1);

            for (int w = 0; w < numWindows; ++w)
                for (auto a : slopes)
                {
                    progress::at ((double) w / numWindows);

                    for (int k = 0; k < size; ++k)
                    {
                        const double u = (k - half) / fps;
                        const double t = a == 0.0 ? u : (std::sqrt (juce::jmax (1.0e-3, 1.0 + 2.0 * a * u)) - 1.0) / a;
                        const double pos = (w * curveHop + t) * fps;
                        const int i = (int) std::floor (pos);
                        const double fr = pos - i;
                        x[(size_t) k] = i >= 0 && i + 1 < n ? (float) (window[(size_t) k] * ((1.0 - fr) * onset[(size_t) i] + fr * onset[(size_t) i + 1])) : 0.0f;
                    }

                    // From the fastest beat on; four sums side by side
                    for (int lag = (int) lags.back(); lag <= maxLag; ++lag)
                    {
                        float s[4] = {};
                        int k = 0;

                        for (; k + lag + 4 <= size; k += 4)
                            for (int q = 0; q < 4; ++q)
                                s[q] += x[(size_t) (k + q)] * x[(size_t) (k + q + lag)];

                        for (; k + lag < size; ++k)
                            s[0] += x[(size_t) k] * x[(size_t) (k + lag)];

                        ac[(size_t) lag] = (double) s[0] + s[1] + s[2] + s[3];
                    }

                    auto at = [&ac] (double lag)
                    {
                        const auto i = (size_t) lag;
                        return ac[i] + (lag - (double) i) * (ac[i + 1] - ac[i]);
                    };

                    for (int v = 0; v < numTempos; ++v)
                        if (const double s = weight[(size_t) v] * (at (lags[(size_t) v]) + 0.5 * at (2.0 * lags[(size_t) v])) / norm; s > score[(size_t) w][(size_t) v])
                        {
                            score[(size_t) w][(size_t) v] = s;
                            slope[(size_t) w][(size_t) v] = a;
                        }
                }

            // Best path: at most 8 % per second, preferably as the slope says
            const int reach = (int) std::ceil (0.08 * curveHop / tempoStep) + 1;
            std::vector<double> sum = score.front();
            std::vector<std::vector<int>> from ((size_t) numWindows, std::vector<int> ((size_t) numTempos, 0));

            for (int w = 1; w < numWindows; ++w)
            {
                std::vector<double> next ((size_t) numTempos, -1.0e9);

                for (int v = 0; v < numTempos; ++v)
                {
                    for (int d = -reach; d <= reach; ++d)
                        if (const int p = v - d; p >= 0 && p < numTempos)
                        {
                            const double miss = d - slope[(size_t) w - 1][(size_t) p] * curveHop / tempoStep;

                            if (const double s = sum[(size_t) p] - 0.03 * miss * miss - 0.01 * d * d; s > next[(size_t) v])
                                next[(size_t) v] = s, from[(size_t) w][(size_t) v] = p;
                        }

                    next[(size_t) v] += score[(size_t) w][(size_t) v];
                }

                sum = std::move (next);
            }

            std::vector<double> path ((size_t) numWindows);
            int v = (int) (std::max_element (sum.begin(), sum.end()) - sum.begin());

            for (int w = numWindows - 1; w >= 0; --w)
            {
                path[(size_t) w] = 60.0 * fps / lags[(size_t) v];
                v = from[(size_t) w][(size_t) v];
            }

            return path;
        }

        // Beats (frames) with a period per frame
        std::vector<int> beatsAlong (const std::vector<float>& onset, const std::vector<double>& period)
        {
            const int n = (int) onset.size();
            std::vector<double> local ((size_t) n, 0.0), cum;
            std::vector<int> back ((size_t) n, -1), beats;
            double rms = 0.0;

            for (int i = 0; i < n; ++i)
            {
                const double p = period[(size_t) i];
                const int w = (int) (p / 3.0);

                for (int k = juce::jmax (0, i - w); k <= juce::jmin (n - 1, i + w); ++k)
                {
                    const double z = (k - i) * 32.0 / p;
                    local[(size_t) i] += onset[(size_t) k] * std::exp (-0.5 * z * z);
                }

                rms += local[(size_t) i] * local[(size_t) i] / n;
            }

            rms = std::sqrt (rms);
            cum = local;

            for (int t = 0; t < n; ++t)
            {
                const double p = period[(size_t) t];
                double best = 0.0;

                for (int q = juce::jmax (0, t - (int) (2.0 * p)); q < t - (int) (p / 2.0); ++q)
                {
                    const double g = std::log ((t - q) / p);

                    if (const double s = cum[(size_t) q] - 100.0 * g * g; s > best)
                        best = s, back[(size_t) t] = q;
                }

                cum[(size_t) t] += best;
            }

            std::vector<int> peaks;
            std::vector<double> heights;

            for (int t = 1; t + 1 < n; ++t)
                if (cum[(size_t) t] > cum[(size_t) t - 1] && cum[(size_t) t] >= cum[(size_t) t + 1])
                    peaks.push_back (t), heights.push_back (cum[(size_t) t]);

            const double limit = 0.5 * median (heights);

            while (! peaks.empty() && cum[(size_t) peaks.back()] < limit)
                peaks.pop_back();

            for (int t = peaks.empty() ? -1 : peaks.back(); t >= 0; t = back[(size_t) t])
                beats.push_back (t);

            std::reverse (beats.begin(), beats.end());

            while (! beats.empty() && local[(size_t) beats.front()] < 0.5 * rms)
                beats.erase (beats.begin());

            while (! beats.empty() && local[(size_t) beats.back()] < 0.5 * rms)
                beats.pop_back();

            return beats;
        }

        // Strongest onset within +-2 frames of a time
        double onsetNear (const std::vector<float>& onset, double frame)
        {
            const int c = (int) std::round (frame);
            double m = 0.0;

            for (int k = c - 2; k <= c + 2; ++k)
                if (k >= 0 && k < (int) onset.size())
                    m = juce::jmax (m, (double) onset[(size_t) k]);

            return m;
        }

        // Frame of the onset peak next to a beat, with fractional part
        double peakFrame (const std::vector<float>& onset, double frame)
        {
            const int n = (int) onset.size(), c = (int) std::round (frame);
            int best = -1;

            for (int k = juce::jmax (1, c - 2); k <= juce::jmin (n - 2, c + 2); ++k)
                if (best < 0 || onset[(size_t) k] > onset[(size_t) best])
                    best = k;

            if (best < 0 || onset[(size_t) best] < 0.5f)
                return frame;

            const double a = onset[(size_t) best - 1], b = onset[(size_t) best], d = onset[(size_t) best + 1], den = a - 2.0 * b + d;
            return b >= a && b >= d && std::abs (den) > 1.0e-9 ? best + 0.5 * (a - d) / den : best;
        }

        // Tempo curve through beats: corners at beat positions, tempo linear in
        // beats between them; a jump is two corners jumpBeats apart
        constexpr double jumpBeats = 0.02;

        struct CurveFit
        {
            std::vector<double> at, bpm;   // corners
            double t0 = 0.0, rms = 1.0e9;  // time of the first corner, error (capped per beat)

            static double span (double v0, double v1, double length, double x)
            {
                const double k = (v1 - v0) / length;
                return std::abs (v1 - v0) < 1.0e-6 * v0 ? 60.0 * x / v0 : 60.0 / k * std::log (juce::jmax (1.0e-6, (v0 + k * x) / v0));
            }

            size_t pieceAt (double beat) const
            {
                size_t i = 0;

                while (i + 2 < at.size() && beat >= at[i + 1])
                    ++i;

                return i;
            }

            double bpmAt (double beat) const
            {
                const auto i = pieceAt (beat);
                return bpm[i] + (bpm[i + 1] - bpm[i]) * (beat - at[i]) / (at[i + 1] - at[i]);
            }

            double timeAt (double beat) const
            {
                const auto i = pieceAt (beat);
                double t = t0;

                for (size_t k = 0; k < i; ++k)
                    t += span (bpm[k], bpm[k + 1], at[k + 1] - at[k], at[k + 1] - at[k]);

                return t + span (bpm[i], bpm[i + 1], at[i + 1] - at[i], beat - at[i]);
            }
        };

        // Gauss-Newton with the outliers damped (beats next to an onset)
        CurveFit fitCurve (std::vector<double> corners, const std::vector<double>& beat, const std::vector<double>& time, int rounds)
        {
            CurveFit c;
            c.at = std::move (corners);
            c.t0 = time.front();
            const size_t m = beat.size(), np = c.at.size() + 1;

            for (auto a : c.at)
            {
                size_t i = 0;

                while (i + 1 < m && beat[i] < a)
                    ++i;

                const size_t lo = i > 3 ? i - 3 : 0, hi = juce::jmin (m - 1, i + 3);
                c.bpm.push_back (juce::jlimit (20.0, 400.0, 60.0 * (beat[hi] - beat[lo]) / juce::jmax (1.0e-3, time[hi] - time[lo])));
            }

            std::vector<double> jac (np), a;

            for (int round = 0; round < rounds; ++round)
            {
                a.assign (np * (np + 1), 0.0);   // normal equations with the right side
                std::vector<CurveFit> moved (c.at.size(), c);

                for (size_t p = 0; p < moved.size(); ++p)
                    moved[p].bpm[p] += 0.01;

                for (size_t i = 0; i < m; ++i)
                {
                    const double model = c.timeAt (beat[i]), r = time[i] - model;
                    const double w = 1.0 / juce::jmax (1.0, std::abs (r) / 0.015);
                    jac[0] = 1.0;

                    for (size_t p = 0; p < moved.size(); ++p)
                        jac[p + 1] = (moved[p].timeAt (beat[i]) - model) / 0.01;

                    for (size_t p = 0; p < np; ++p)
                    {
                        for (size_t q = 0; q < np; ++q)
                            a[p * (np + 1) + q] += w * w * jac[p] * jac[q];

                        a[p * (np + 1) + np] += w * w * jac[p] * r;
                    }
                }

                for (size_t p = 0; p < np; ++p)
                    a[p * (np + 1) + p] *= 1.0 + 1.0e-6;

                for (size_t p = 0; p < np; ++p)
                    for (size_t q = 0; q < np; ++q)
                        if (q != p && std::abs (a[p * (np + 1) + p]) > 1.0e-30)
                        {
                            const double f = a[q * (np + 1) + p] / a[p * (np + 1) + p];

                            for (size_t k = p; k <= np; ++k)
                                a[q * (np + 1) + k] -= f * a[p * (np + 1) + k];
                        }

                auto step = [&] (size_t p) { const double d = a[p * (np + 1) + p]; return std::abs (d) > 1.0e-30 ? a[p * (np + 1) + np] / d : 0.0; };
                c.t0 += step (0);

                for (size_t p = 0; p < c.bpm.size(); ++p)
                    c.bpm[p] = juce::jlimit (20.0, 400.0, c.bpm[p] + juce::jlimit (-20.0, 20.0, step (p + 1)));
            }

            double sq = 0.0;

            for (size_t i = 0; i < m; ++i)
            {
                const double r = juce::jmin (0.04, std::abs (time[i] - c.timeAt (beat[i])));
                sq += r * r / (double) m;
            }

            c.rms = std::sqrt (sq);
            return c;
        }

        // As few corners as explain the beats; they lie on downbeats, at least
        // two bars apart
        CurveFit searchCurve (const std::vector<double>& beatIn, const std::vector<double>& timeIn, int phase, int meter)
        {
            struct Corner
            {
                int beat;
                bool jump;
                bool operator== (const Corner& o) const { return beat == o.beat && jump == o.jump; }
            };
            using Corners = std::vector<Corner>;

            // At most 200 beats for the search
            std::vector<double> beat, time;
            const size_t every = beatIn.size() / 200 + 1;

            for (size_t i = 0; i < beatIn.size(); i += every)
                beat.push_back (beatIn[i]), time.push_back (timeIn[i]);

            if (beat.back() != beatIn.back())
                beat.push_back (beatIn.back()), time.push_back (timeIn.back());

            const double last = beatIn.back();
            const int apart = 2 * meter;
            std::vector<int> places;

            for (int c = phase; c <= last - apart; c += meter)
                if (c >= apart)
                    places.push_back (c);

            const int coarse = (int) places.size() / 40 + 1;

            auto free = [&] (const Corners& q, int c, int except)
            {
                for (int i = 0; i < (int) q.size(); ++i)
                    if (i != except && std::abs (q[(size_t) i].beat - c) < apart)
                        return false;

                return c >= apart && c <= last - apart;
            };

            auto solve = [&] (Corners q, bool all = false)
            {
                progress::check();
                std::sort (q.begin(), q.end(), [] (auto& x, auto& y) { return x.beat < y.beat; });
                std::vector<double> at { 0.0 };

                for (auto& c : q)
                {
                    at.push_back (c.beat);

                    if (c.jump)
                        at.push_back (c.beat + jumpBeats);
                }

                at.push_back (last);
                return all ? fitCurve (at, beatIn, timeIn, 8) : fitCurve (at, beat, time, 3);
            };

            Corners corners;
            auto cur = solve (corners);

            while (corners.size() < 7 && cur.rms > 0.005)
            {
                Corners best;
                CurveFit bestFit;

                auto consider = [&] (const Corners& q, double handicap)
                {
                    if (auto f = solve (q); f.rms * handicap < bestFit.rms)
                        best = q, bestFit = f;
                };

                // One corner, or two for a short change
                for (size_t i = 0; i < places.size(); i += (size_t) coarse)
                {
                    if (! free (corners, places[i], -1))
                        continue;

                    auto q = corners;
                    q.push_back ({ places[i], false });
                    consider (q, 1.0);
                    q.back().jump = true;
                    consider (q, 1.1);
                    q.back().jump = false;

                    for (int length : { 2, 4 })
                        if (free (q, places[i] + length * meter, -1))
                        {
                            auto two = q;
                            two.push_back ({ places[i] + length * meter, false });
                            consider (two, 1.3);
                        }
                }

                if (best.empty())
                    break;

                // Move every corner, or make it a jump, while that helps
                for (int sweep = 0; sweep < 3; ++sweep)
                {
                    const auto before = best;

                    for (int i = 0; i < (int) best.size(); ++i)
                        for (auto c : places)
                        {
                            const int dist = std::abs (c - best[(size_t) i].beat) / meter;

                            if (! free (best, c, i) || (dist > coarse && dist % coarse != 0))
                                continue;

                            for (bool jump : { false, true })
                            {
                                auto q = best;
                                q[(size_t) i] = { c, jump };

                                if (q[(size_t) i] == best[(size_t) i])
                                    continue;

                                if (auto f = solve (q); f.rms * (jump && ! best[(size_t) i].jump ? 1.1 : 1.0) < 0.98 * bestFit.rms)
                                    best = q, bestFit = f;
                            }
                        }

                    if (best == before)
                        break;
                }

                if (bestFit.rms > 0.8 * cur.rms)
                    break;

                corners = best;
                cur = bestFit;
            }

            // Corners that hardly explain anything go again
            for (bool gone = true; gone;)
            {
                gone = false;

                for (size_t i = 0; i < corners.size() && ! gone; ++i)
                {
                    auto q = corners;
                    q.erase (q.begin() + (long) i);

                    if (auto f = solve (q); f.rms < juce::jmax (0.004, 1.2 * cur.rms))
                        corners = q, cur = f, gone = true;
                }
            }

            return solve (corners, true);
        }

        struct StraightGrid { double score = 0.0, period = 0.0, phase = 0.0; };

        // The straight grid (frames) that hits the strongest onsets, near one of the tempos
        StraightGrid bestStraightGrid (const std::vector<float>& onset, double fps, const std::vector<double>& tempos)
        {
            const int n = (int) onset.size();
            std::vector<double> strength ((size_t) n);
            StraightGrid best;

            for (int i = 0; i < n; ++i)
                strength[(size_t) i] = onsetNear (onset, i);

            for (auto t : tempos)
                for (double share = 0.97; share <= 1.03; share += 0.0005)
                {
                    progress::check();
                    const double period = 60.0 * fps / (t * share);

                    for (double phase = 0.0; phase < period; phase += 2.0)
                    {
                        double s = 0.0;
                        int count = 0;

                        for (double x = phase; x < n - 1; x += period, ++count)
                            s += strength[(size_t) std::round (x)];

                        if (count > 0 && s / count > best.score)
                            best = { s / count, period, phase };
                    }
                }

            return best;
        }
    }

    TempoResult detectTempoCurve (const Features& f)
    {
        const auto steady = detectTempo (f);
        const auto& onset = f.onset;
        const int n = (int) onset.size();

        if (f.fps <= 0.0 || f.duration < 8.0 || n < 8)
            return steady;

        // Even beats over the whole source: nothing to follow
        if (steady.valid && steady.maxDriftMs < 20.0 && ! steady.straightened && ! steady.snapped)
        {
            int first = 0, last = n - 1;

            while (first < last && onset[(size_t) first] < 1.0f)
                ++first;

            while (last > first && onset[(size_t) last] < 1.0f)
                --last;

            if (steady.beats.front() - first / f.fps < 3.0 && last / f.fps - steady.beats.back() < 3.0)
                return steady;
        }

        const auto path = tempoPath (onset, f.fps);
        std::vector<double> period ((size_t) n);

        for (int i = 0; i < n; ++i)
        {
            const double w = juce::jmin (i / f.fps / curveHop, (double) path.size() - 1.0);
            const auto k = juce::jmin ((size_t) w, path.size() - 1), k1 = juce::jmin (k + 1, path.size() - 1);
            period[(size_t) i] = 60.0 * f.fps / (path[k] + (w - (double) k) * (path[k1] - path[k]));
        }

        const auto tracked = beatsAlong (onset, period);

        if (tracked.size() < 16)
            return steady;

        // Warp: tracked beat k at first + k * mean period, outside at the edge tempo
        const double mean = (double) (tracked.back() - tracked.front()) / (double) (tracked.size() - 1);
        std::vector<double> from;   // original frame per beat of the warped time

        for (auto b : tracked)
            from.push_back (peakFrame (onset, b));

        const double edge0 = (from[4] - from[0]) / 4.0, edge1 = (from.back() - from[from.size() - 5]) / 4.0;
        const double lead = from.front() / edge0;                                         // beats before the first one
        const double length = lead + (double) (from.size() - 1) + (n - from.back()) / edge1;

        auto original = [&] (double warpedFrame)
        {
            const double b = warpedFrame / mean - lead;

            if (b <= 0.0)
                return from.front() + b * edge0;

            if (b >= (double) (from.size() - 1))
                return from.back() + (b - (double) (from.size() - 1)) * edge1;

            const auto k = (size_t) b;
            return from[k] + (b - (double) k) * (from[k + 1] - from[k]);
        };

        Features w;
        w.fps = f.fps;
        w.chromaFps = f.chromaFps;
        const int wn = (int) (length * mean);
        w.duration = wn / f.fps;

        auto pick = [&] (const std::vector<float>& v, double x)
        {
            const double p = juce::jlimit (0.0, (double) v.size() - 1.0, x);
            const auto i = (size_t) p, j = juce::jmin (i + 1, v.size() - 1);
            return (float) (v[i] + (p - (double) i) * (v[j] - v[i]));
        };

        for (int i = 0; i < wn; ++i)
        {
            const double x = original (i);
            w.onset.push_back (pick (onset, x));
            w.lowOnset.push_back (pick (f.lowOnset, x));
            w.midOnset.push_back (pick (f.midOnset, x));
            w.bandEnergy.push_back (f.bandEnergy[(size_t) juce::jlimit (0, n - 1, (int) std::round (x))]);
        }

        if (! f.chroma.empty())
            for (int i = 0; i < (int) (w.duration * f.chromaFps); ++i)
                w.chroma.push_back (f.chroma[(size_t) juce::jlimit (0, (int) f.chroma.size() - 1,
                                                                    (int) std::round (original (i / f.chromaFps * f.fps) / f.fps * f.chromaFps))]);

        auto r = detectTempo (w);

        if (! r.valid || r.beats.size() < 16 || r.downbeats.empty())
            return steady;

        // Back to the time of the source, counted in beats
        const double beatLength = 60.0 / r.bpm;
        std::vector<double> beat, time;

        for (auto b : r.beats)
        {
            beat.push_back (std::round ((b - r.beats.front()) / beatLength));
            time.push_back (peakFrame (onset, original (b * f.fps)) / f.fps);
        }

        const int meter = r.beatsPerBar;
        const int firstDown = (int) std::round ((r.downbeats.front() - r.beats.front()) / beatLength);

        for (auto& d : r.downbeats)
        {
            const auto k = (size_t) (std::find (r.beats.begin(), r.beats.end(), d) - r.beats.begin());
            d = time[juce::jmin (k, time.size() - 1)];
        }

        // Last beats on the tail instead of an onset would bend the end: no
        // onset there, or more than 12 % off the beat before
        auto tail = [&]
        {
            const auto i = beat.size() - 1;
            auto gap = [&] (size_t k) { return (time[k] - time[k - 1]) / juce::jmax (1.0, beat[k] - beat[k - 1]); };
            return onsetNear (onset, time[i] * f.fps) < 1.0 || std::abs (gap (i) / gap (i - 1) - 1.0) > 0.12;
        };

        while (beat.size() > 16 && tail())
            beat.pop_back(), time.pop_back();

        while (r.downbeats.size() > 1 && r.downbeats.back() > time.back())
            r.downbeats.pop_back();

        r.beats = time;
        const auto fit = searchCurve (beat, time, firstDown, meter);
        const auto [slowest, fastest] = std::minmax_element (fit.bpm.begin(), fit.bpm.end());

        if (fit.rms > 0.02 || *fastest < 1.03 * *slowest)
            return steady;

        std::vector<double> tempos { *slowest, *fastest, r.bpm, 60.0 * (beat.back() - beat.front()) / (time.back() - time.front()) };

        for (size_t i = 0; i + 1 < fit.at.size(); ++i)
            tempos.push_back (0.5 * (fit.bpm[i] + fit.bpm[i + 1]));

        const auto grid = bestStraightGrid (onset, f.fps, tempos);
        double onCurve = 0.0, onGrid = 0.0, together = 0.0;
        int apart = 0;

        for (auto b : beat)
        {
            const double fr = fit.timeAt (b) * f.fps;
            const double g = grid.phase + std::round ((fr - grid.phase) / grid.period) * grid.period;

            if (std::abs (fr - g) > 0.04 * f.fps)
                onCurve += onsetNear (onset, fr), onGrid += onsetNear (onset, g), ++apart;
            else
                together += onsetNear (onset, fr);
        }

        const int same = (int) beat.size() - apart;

        // Values from the counter-check (synthetic ramps, up to 20 ms jitter,
        // against 20-s and 40-s windows of steady songs whose tracking
        // wandered in parts without drums): beats close to the curve (up to
        // 10 ms, the songs 14 ms and more) need less proof than loose ones
        const bool close = fit.rms < 0.012;

        if (apart < (close ? 8 : 16) || onCurve < (close ? 1.2 : 1.5) * onGrid || (same >= 6 && onCurve / apart < 0.5 * together / same))
            return steady;

        // Up and down again within a few bars: the tracking wandered
        int turns = 0, direction = 0;

        for (size_t i = 0; i + 1 < fit.bpm.size(); ++i)
            if (const double step = fit.bpm[i + 1] / fit.bpm[i] - 1.0; std::abs (step) > 0.02)
            {
                turns += direction * step < 0.0 ? 1 : 0;
                direction = step > 0.0 ? 1 : -1;
            }

        if (turns >= 2 && turns * 8 * meter > beat.back())
            return steady;

        for (size_t i = 0; i + 1 < fit.at.size(); ++i)
        {
            if (fit.at[i + 1] - fit.at[i] < 0.5)
                continue;   // a jump

            // A last bar with all its beats counts to its end
            const bool fill = i + 2 == fit.at.size() && ((int) fit.at[i + 1] + 1 - firstDown) % meter == 0;
            const double endBeat = std::floor (fit.at[i + 1]) + (fill ? 1.0 : 0.0);

            TempoSpan s;
            s.start = fit.timeAt (fit.at[i]);
            s.end = fit.timeAt (fill ? endBeat : fit.at[i + 1]);
            s.startBar = 1.0 + (std::floor (fit.at[i]) - firstDown) / meter;
            s.bars = (endBeat - std::floor (fit.at[i])) / meter;
            s.bpm = fit.bpm[i];
            s.bpmEnd = fill ? fit.bpmAt (endBeat) : fit.bpm[i + 1];

            // Under 1.5 % it is a constant tempo
            if (std::abs (s.bpmEnd / s.bpm - 1.0) < 0.015)
                s.bpm = s.bpmEnd = 60.0 * s.bars * meter / (s.end - s.start);

            if (! r.curve.empty())
                if (auto& p = r.curve.back(); ! p.ramps() && ! s.ramps() && std::abs (s.bpm / p.bpm - 1.0) < 0.015)
                {
                    p.end = s.end;
                    p.bars += s.bars;
                    p.bpm = p.bpmEnd = 60.0 * p.bars * meter / (p.end - p.start);
                    continue;
                }

            r.curve.push_back (s);
        }

        if (r.curve.size() == 1 && ! r.curve.front().ramps())
            return steady;

        // Mean tempo and distance from one straight grid
        double mx = 0.0, my = 0.0, sxx = 0.0, sxy = 0.0;

        for (size_t i = 0; i < beat.size(); ++i)
            mx += beat[i] / (double) beat.size(), my += time[i] / (double) beat.size();

        for (size_t i = 0; i < beat.size(); ++i)
            sxx += (beat[i] - mx) * (beat[i] - mx), sxy += (beat[i] - mx) * (time[i] - my);

        r.bpm = 60.0 * (beat.back() - beat.front()) / (time.back() - time.front());
        r.maxDriftMs = 0.0;

        for (size_t i = 0; i < beat.size(); ++i)
            r.maxDriftMs = juce::jmax (r.maxDriftMs, 1000.0 * std::abs (time[i] - my - sxy / sxx * (beat[i] - mx)));

        r.straightened = r.snapped = false;
        return r;
    }

    TempoResult detectClipTempo (const MonoAudio& audio, bool curve)
    {
        const auto once = computeFeatures (audio);

        if (once.duration >= 4.0)
            return curve ? detectTempoCurve (once) : detectTempo (once);

        // One bar at 240 BPM is the shortest loop. Repeating makes every sound
        // periodic, so the hits must be there in one pass already
        if (once.duration < 0.99)
            return {};

        std::vector<double> hits;

        for (size_t i = 0; i < once.onset.size(); ++i)
            if (once.onset[i] > 1.0f && (i == 0 || once.onset[i] >= once.onset[i - 1])
                && (i + 1 == once.onset.size() || once.onset[i] > once.onset[i + 1]))
                hits.push_back ((double) i / once.fps);

        if (hits.size() < 3)
            return {};

        MonoAudio repeated;
        repeated.sampleRate = audio.sampleRate;

        for (int k = (int) std::ceil (12.0 / once.duration) + 1; --k >= 0;)
            repeated.samples.insert (repeated.samples.end(), audio.samples.begin(), audio.samples.end());

        auto r = detectTempo (computeFeatures (repeated));

        if (! r.valid || r.confidence < 0.3)
            return {};

        const double heard = r.bpm * once.duration / 60.0;
        const int count = juce::roundToInt (heard);

        if (count < 3 || (count % 4 != 0 && count % 3 != 0) || std::abs (heard - count) > 0.02 * count)
            return {};

        const double period = once.duration / count;

        // How well the hits lie on a grid (1 = all on it, 0 = anywhere): 16ths,
        // or triplets for swing. Without it any noise with hits got a tempo
        auto onGrid = [&] (double step)
        {
            double cx = 0.0, cy = 0.0;

            for (auto t : hits)
            {
                cx += std::cos (juce::MathConstants<double>::twoPi * t / step);
                cy += std::sin (juce::MathConstants<double>::twoPi * t / step);
            }

            return std::hypot (cx, cy) / (double) hits.size();
        };

        if (juce::jmax (onGrid (period / 4.0), onGrid (period / 3.0)) < 0.6)
            return {};

        // Beats of one pass: the phase is the mean over all passes
        double x = 0.0, y = 0.0;

        for (auto b : r.beats)
        {
            x += std::cos (juce::MathConstants<double>::twoPi * b / period);
            y += std::sin (juce::MathConstants<double>::twoPi * b / period);
        }

        auto phase = std::atan2 (y, x) / juce::MathConstants<double>::twoPi * period;

        // A hit right at the start may be heard a little before it
        if (phase < 0.0)
            phase = phase > -0.03 ? 0.0 : phase + period;

        r.bpm = 60.0 / period;
        r.beats.clear();
        r.downbeats.clear();

        for (int k = 0; k < count; ++k)
            r.beats.push_back (phase + k * period);

        return r;
    }

    const TempoSpan& TempoResult::spanAt (double bar) const
    {
        for (auto& s : curve)
            if (bar < s.endBar())
                return s;

        return curve.back();
    }

    double TempoResult::timeOfBar (double bar) const
    {
        const auto& s = spanAt (bar);
        const double beatsIn = (bar - s.startBar) * beatsPerBar;

        if (bar <= s.startBar)
            return s.start + beatsIn * 60.0 / s.bpm;

        if (bar >= s.endBar())
            return s.end + (bar - s.endBar()) * beatsPerBar * 60.0 / s.bpmEnd;

        // Linear in beats: the time is the logarithm of the tempo
        const double glide = (s.bpmEnd - s.bpm) / (s.bars * beatsPerBar);
        return s.start + (s.ramps() ? 60.0 / glide * std::log (s.bpmAt (bar) / s.bpm) : beatsIn * 60.0 / s.bpm);
    }

    double TempoResult::barAt (double seconds) const
    {
        double lo = -1.0, hi = 1.0;

        while (timeOfBar (lo) > seconds)
            lo *= 2.0;

        while (timeOfBar (hi) < seconds)
            hi *= 2.0;

        for (int k = 0; k < 50; ++k)
        {
            const double mid = 0.5 * (lo + hi);
            (timeOfBar (mid) < seconds ? lo : hi) = mid;
        }

        return 0.5 * (lo + hi);
    }

    const std::vector<ChordType>& chordTypes()
    {
        static const std::vector<ChordType> types = {
            { "", { 0, 4, 7 } }, { "m", { 0, 3, 7 } }, { "7", { 0, 4, 7, 10 } }, { "maj7", { 0, 4, 7, 11 } },
            { "m7", { 0, 3, 7, 10 } }, { "dim", { 0, 3, 6 } }, { "sus4", { 0, 5, 7 } }, { "sus2", { 0, 2, 7 } }, { "5", { 0, 7 } },
        };
        return types;
    }

    juce::String pitchName (int pc, bool flats)
    {
        static const char* sharp[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        static const char* flat[] = { "C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B" };
        pc = ((pc % 12) + 12) % 12;
        return flats ? flat[pc] : sharp[pc];
    }

    bool keyUsesFlats (int tonic, bool minor)
    {
        // Major with flats: F Bb Eb Ab Db (F# major with sharps, not Gb major — more
        // common); minor via the relative major key
        auto major = minor ? (tonic + 3) % 12 : tonic;
        return major == 5 || major == 10 || major == 3 || major == 8 || major == 1;
    }

    bool isRelativeKey (const KeyCandidate& a, const KeyCandidate& b)
    {
        if (a.minor == b.minor)
            return false;

        return a.minor ? (a.tonic + 3) % 12 == b.tonic : (b.tonic + 3) % 12 == a.tonic;
    }

    KeyResult detectKey (const Features& f, const std::vector<double>& beats)
    {
        KeyResult r;
        const int n = (int) f.chroma.size();

        if (n == 0 || f.chromaFps <= 0.0)
            return r;

        // Silent frames (below 2 % of the loudest) do not count
        const float maxEnergy = *std::max_element (f.chromaEnergy.begin(), f.chromaEnergy.end());
        auto audible = [&] (int i) { return f.chromaEnergy[(size_t) i] > 0.02f * maxEnergy && maxEnergy > 1e-6f; };

        // 1. Key: key chroma per frame to max 1, times the root of its
        //    sum, over all audible frames against the
        //    Krumhansl-Kessler profiles in all 24 positions (Pearson)
        std::array<double, 12> total {};

        for (int i = 0; i < n && i < (int) f.keyChroma.size(); ++i)
        {
            auto& k = f.keyChroma[(size_t) i];
            auto mx = *std::max_element (k.begin(), k.end());

            if (audible (i) && mx > 1e-6f)
                for (size_t p = 0; p < 12; ++p)
                    total[p] += k[p] / mx * std::sqrt ((double) std::accumulate (k.begin(), k.end(), 0.0f));
        }

        if (std::accumulate (total.begin(), total.end(), 0.0) <= 0.0)
            return r;

        static const double majorProfile[] = { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
        static const double minorProfile[] = { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };

        auto pearson = [] (const std::array<double, 12>& a, const double* prof, int shift)
        {
            double ma = 0, mb = 0;

            for (int i = 0; i < 12; ++i) { ma += a[(size_t) i]; mb += prof[i]; }

            ma /= 12; mb /= 12;
            double num = 0, da = 0, db = 0;

            for (int i = 0; i < 12; ++i)
            {
                auto x = a[(size_t) ((i + shift) % 12)] - ma, y = prof[i] - mb;
                num += x * y; da += x * x; db += y * y;
            }

            return da > 0 && db > 0 ? num / std::sqrt (da * db) : 0.0;
        };

        for (int t = 0; t < 12; ++t)
        {
            r.keys.push_back ({ t, false, pearson (total, majorProfile, t) });
            r.keys.push_back ({ t, true, pearson (total, minorProfile, t) });
        }

        std::sort (r.keys.begin(), r.keys.end(), [] (auto& a, auto& b) { return a.score > b.score; });
        // Distance to the nearest key that is not the relative key
        // (A minor vs C major share all notes — that is no uncertainty
        // about the scale, only about the centre)
        size_t other = 1;

        while (other < r.keys.size() && isRelativeKey (r.keys[0], r.keys[other]))
            ++other;

        r.confidence = juce::jlimit (0.0, 1.0, (r.keys[0].score - r.keys[other].score) * 4.0 + juce::jmax (0.0, r.keys[0].score - 0.5));

        // 2. Chords: segments per beat (without beats per 0.5 s), chroma mean
        //    against templates (cosine), Viterbi with change penalty
        std::vector<double> bounds;

        if (beats.size() >= 2)
        {
            bounds = beats;

            if (bounds.front() > 0.25)
                bounds.insert (bounds.begin(), 0.0);

            bounds.push_back (juce::jmin (f.duration, bounds.back() + (beats.back() - beats[beats.size() - 2])));
        }
        else
            for (double t = 0.0; t < f.duration; t += 0.5)
                bounds.push_back (t);

        if (bounds.back() < f.duration - 0.05)
            bounds.push_back (f.duration);

        const auto& types = chordTypes();
        const int numStates = 12 * (int) types.size() + 1;   // last = no chord
        const int noChord = numStates - 1;
        std::vector<std::array<float, 12>> templates;

        for (int root = 0; root < 12; ++root)
            for (auto& ct : types)
            {
                std::array<float, 12> tpl {};

                for (auto iv : ct.intervals)
                    tpl[(size_t) ((root + iv) % 12)] = 1.0f;

                templates.push_back (tpl);
            }

        const size_t segs = bounds.size() - 1;
        std::vector<std::vector<double>> emit (segs, std::vector<double> ((size_t) numStates, 0.0));

        for (size_t s = 0; s < segs; ++s)
        {
            progress::at ((double) s / (double) segs);
            auto c0 = juce::jlimit (0, n - 1, (int) std::floor (bounds[s] * f.chromaFps));
            auto c1 = juce::jlimit (c0 + 1, n, (int) std::ceil (bounds[s + 1] * f.chromaFps));
            std::array<double, 12> c {};
            int heard = 0;

            for (int k = c0; k < c1; ++k)
                if (audible (k))
                {
                    ++heard;

                    for (size_t p = 0; p < 12; ++p)
                        c[p] += f.chroma[(size_t) k][p];
                }

            double norm = 0.0;

            for (auto x : c)
                norm += x * x;

            norm = std::sqrt (norm);
            // No chord: silence, or flat chroma (noise, drums)
            double flatness = 0.0;

            if (norm > 0)
            {
                double mx = *std::max_element (c.begin(), c.end()), mean = std::accumulate (c.begin(), c.end(), 0.0) / 12.0;
                flatness = mean / mx;
            }

            emit[s][(size_t) noChord] = heard == 0 || norm <= 0 ? 1.0 : juce::jlimit (0.0, 1.0, (flatness - 0.45) * 2.0);

            for (int st = 0; st < noChord; ++st)
            {
                if (heard == 0 || norm <= 0)
                    continue;

                auto& tpl = templates[(size_t) st];
                double dot = 0.0, tn = 0.0, mx = 0.0, weakest = 1e9;

                for (size_t p = 0; p < 12; ++p)
                {
                    dot += c[p] * tpl[p];
                    tn += tpl[p];
                    mx = juce::jmax (mx, c[p]);

                    if (tpl[p] > 0)
                        weakest = juce::jmin (weakest, c[p]);
                }

                // Cosine, damped if a chord tone is missing (a single tone
                // is no major chord); seventh chords, sus and 5 only if they
                // fit clearly better
                auto sim = dot / (norm * std::sqrt (tn)) * (0.5 + 0.5 * juce::jmin (1.0, 2.0 * weakest / mx));
                auto type = st % (int) types.size();
                emit[s][(size_t) st] = sim - (type >= 2 ? 0.06 : 0.0);
            }
        }

        constexpr double switchPenalty = 0.08;
        std::vector<std::vector<int>> backPtr (segs, std::vector<int> ((size_t) numStates, 0));
        std::vector<double> score ((size_t) numStates), next ((size_t) numStates);

        for (int st = 0; st < numStates; ++st)
            score[(size_t) st] = emit[0][(size_t) st];

        for (size_t s = 1; s < segs; ++s)
        {
            auto best = (int) (std::max_element (score.begin(), score.end()) - score.begin());

            for (int st = 0; st < numStates; ++st)
            {
                auto stay = score[(size_t) st], change = score[(size_t) best] - switchPenalty;
                backPtr[s][(size_t) st] = stay >= change ? st : best;
                next[(size_t) st] = juce::jmax (stay, change) + emit[s][(size_t) st];
            }

            std::swap (score, next);
        }

        std::vector<int> path (segs);
        path[segs - 1] = (int) (std::max_element (score.begin(), score.end()) - score.begin());

        for (size_t s = segs - 1; s > 0; --s)
            path[s - 1] = backPtr[s][(size_t) path[s]];

        for (size_t s = 0; s < segs; ++s)
        {
            auto st = path[s];

            if (! r.chords.empty() && (r.chords.back().root < 0 ? noChord : r.chords.back().root * (int) types.size() + r.chords.back().type) == st)
            {
                auto& c = r.chords.back();
                auto len0 = c.end - c.start, len1 = bounds[s + 1] - bounds[s];
                c.confidence = (c.confidence * len0 + emit[s][(size_t) st] * len1) / (len0 + len1);
                c.end = bounds[s + 1];
                continue;
            }

            Chord c;
            c.start = bounds[s];
            c.end = bounds[s + 1];
            c.root = st == noChord ? -1 : st / (int) types.size();
            c.type = st == noChord ? 0 : st % (int) types.size();
            c.confidence = emit[s][(size_t) st];
            r.chords.push_back (c);
        }

        r.valid = true;
        return r;
    }

    StructureResult analyzeStructure (const MonoAudio& a, const Features& f, const TempoResult& tempo, const KeyResult& key)
    {
        StructureResult r;

        if (a.samples.empty() || f.fps <= 0.0)
            return r;

        // 1. Bars: from the downbeat in the bar grid; pickup before it as
        //    its own "bar 0"; without pulse blocks of 2 s
        std::vector<double> starts;
        r.grid = tempo.valid && ! tempo.downbeats.empty();

        if (r.grid)
        {
            const double barLen = 60.0 / tempo.bpm * tempo.beatsPerBar;
            r.barLength = barLen;
            r.firstDownbeat = tempo.downbeats.front();
            // The downbeats from the tracking, gaps (skipped beats)
            // filled with the grid
            auto downbeatNear = [&] (double t, double len)
            {
                double best = t;

                for (auto d : tempo.downbeats)
                    if (std::abs (d - t) < 0.15 * len)
                        best = d;

                return best;
            };

            if (tempo.curve.empty())
            {
                double t = r.firstDownbeat;

                while (t - barLen > 0.05)
                    t -= barLen;

                if (t > 0.05)
                    starts.push_back (0.0);   // pickup

                for (; t < f.duration - 0.6 * barLen; t += barLen)
                {
                    t = downbeatNear (t, barLen);
                    starts.push_back (t);
                }
            }
            else
            {
                // Changing tempo: every bar as long as the curve says
                int bar = 1;

                while (tempo.timeOfBar (bar - 1) > 0.05)
                    --bar;

                if (tempo.timeOfBar (bar) > 0.05)
                    starts.push_back (0.0);   // pickup

                for (;; ++bar)
                {
                    const double t = tempo.timeOfBar (bar), len = tempo.timeOfBar (bar + 1) - t;

                    if (t >= f.duration - 0.6 * len)
                        break;

                    starts.push_back (juce::jmax (0.0, downbeatNear (t, len)));
                }
            }
        }
        else
            for (double t = 0.0; t < f.duration - 0.5; t += 2.0)
                starts.push_back (t);

        if (starts.size() < 2)
            return r;

        starts.push_back (f.duration);

        // 2. Features per bar
        auto frameOf = [&] (double t, double fps, size_t size) { return (size_t) juce::jlimit (0, (int) size, (int) std::round (t * fps)); };

        for (size_t b = 0; b + 1 < starts.size(); ++b)
        {
            progress::at ((double) b / (double) starts.size());
            BarInfo bi;
            bi.start = starts[b];
            bi.end = starts[b + 1];
            bi.pickup = r.grid && b == 0 && bi.start < r.firstDownbeat - 0.05;

            auto s0 = (size_t) juce::jlimit (0.0, (double) a.samples.size(), bi.start * a.sampleRate);
            auto s1 = (size_t) juce::jlimit ((double) s0, (double) a.samples.size(), bi.end * a.sampleRate);
            double sq = 0.0;

            for (auto i = s0; i < s1; ++i)
                sq += (double) a.samples[i] * a.samples[i];

            bi.rmsDb = s1 > s0 ? juce::Decibels::gainToDecibels (std::sqrt (sq / (double) (s1 - s0)), -100.0) : -100.0;

            auto o0 = frameOf (bi.start, f.fps, f.onset.size()), o1 = frameOf (bi.end, f.fps, f.onset.size());
            std::array<double, 3> be {};
            int peaks = 0;

            for (auto i = o0; i < o1; ++i)
            {
                for (size_t k = 0; k < 3; ++k)
                    be[k] += f.bandEnergy[i][k];

                if (i > 0 && i + 1 < f.onset.size() && f.onset[i] > 1.0f && f.onset[i] >= f.onset[i - 1] && f.onset[i] > f.onset[i + 1])
                    ++peaks;
            }

            auto total = be[0] + be[1] + be[2];

            for (size_t k = 0; k < 3; ++k)
                bi.bandsDb[k] = total > 0.0 && be[k] > 0.0 ? 10.0 * std::log10 (be[k] / total) : -60.0;

            const double bpm = tempo.curve.empty() ? tempo.bpm : [&] { const auto bar = tempo.barAt (0.5 * (bi.start + bi.end)); return tempo.spanAt (bar).bpmAt (bar); }();
            bi.density = peaks / juce::jmax (1.0, (bi.end - bi.start) / (r.grid ? 60.0 / bpm : 0.5));

            auto c0 = frameOf (bi.start, f.chromaFps, f.chroma.size()), c1 = frameOf (bi.end, f.chromaFps, f.chroma.size());

            for (auto i = c0; i < c1; ++i)
                for (size_t p = 0; p < 12; ++p)
                    bi.chroma[p] += f.chroma[i][p] * f.chromaEnergy[i];

            double cn = 0.0;

            for (auto x : bi.chroma)
                cn += x * x;

            if (cn > 0.0)
                for (auto& x : bi.chroma)
                    x /= std::sqrt (cn);

            // Chord at the bar start (the chord that fills the bar longest)
            double bestOverlap = 0.0;

            for (size_t c = 0; c < key.chords.size(); ++c)
            {
                auto ov = juce::jmin (bi.end, key.chords[c].end) - juce::jmax (bi.start, key.chords[c].start);

                if (ov > bestOverlap)
                {
                    bestOverlap = ov;
                    bi.chord = (int) c;
                }
            }

            r.bars.push_back (bi);
        }

        // Silence at the edge (lead-in, tail below -60 dB) belongs to no part
        while (r.bars.size() > 2 && r.bars.back().rmsDb < -60.0)
            r.bars.pop_back();

        while (r.bars.size() > 2 && r.bars.front().rmsDb < -60.0)
            r.bars.erase (r.bars.begin());

        // 3. Boundaries: novelty between the bars (Foote: distance of the K bars
        //    before to the K after minus the distance within), preferably
        //    at 4-/2-bar phrases; minimum length 4 bars (2 without pulse)
        const size_t nb = r.bars.size();
        double rmsMin = 1e9, rmsMax = -1e9;

        for (auto& bi : r.bars)
            if (bi.rmsDb > -90.0)
            {
                rmsMin = juce::jmin (rmsMin, bi.rmsDb);
                rmsMax = juce::jmax (rmsMax, bi.rmsDb);
            }

        auto dist = [&] (const BarInfo& x, const BarInfo& y)
        {
            double cos = 0.0;

            for (size_t p = 0; p < 12; ++p)
                cos += x.chroma[p] * y.chroma[p];

            double d = 1.0 - cos;   // 0..1
            d += std::abs (x.rmsDb - y.rmsDb) / 12.0;
            d += std::abs (x.density - y.density) / 2.0;

            for (size_t k = 0; k < 3; ++k)
                d += std::abs (x.bandsDb[k] - y.bandsDb[k]) / 12.0;

            return d;
        };

        const int K = r.grid ? 4 : 3;
        std::vector<double> novelty (nb, 0.0);

        for (size_t b = 1; b < nb; ++b)
        {
            int lo = juce::jmax (0, (int) b - K), hi = juce::jmin ((int) nb, (int) b + K);

            if ((int) b - lo < 1 || hi - (int) b < 1)
                continue;

            double cross = 0.0, within = 0.0;
            int nc = 0, nw = 0;

            for (int i = lo; i < hi; ++i)
                for (int j = i + 1; j < hi; ++j)
                {
                    auto d = dist (r.bars[(size_t) i], r.bars[(size_t) j]);

                    if ((i < (int) b) != (j < (int) b)) { cross += d; ++nc; }
                    else { within += d; ++nw; }
                }

            novelty[b] = juce::jmax (0.0, (nc > 0 ? cross / nc : 0.0) - (nw > 0 ? within / nw : 0.0));

            if (r.grid)
            {
                // Phrase bonus relative to the downbeat (pickup not counted)
                auto barNo = (int) b - (r.bars.front().pickup ? 1 : 0);
                novelty[b] *= barNo % 4 == 0 ? 1.0 : barNo % 2 == 0 ? 0.85 : 0.7;
            }
        }

        // Boundaries = local maxima of the novelty (+-2 bars) above a
        // threshold relative to the strongest change — a global threshold
        // would let large changes (intro -> drums) hide the smaller ones (verse ->
        // chorus)
        const double maxNovelty = *std::max_element (novelty.begin(), novelty.end());
        const double thresh = juce::jmax (0.15, 0.1 * maxNovelty);
        const int minLen = r.grid ? 4 : 2;
        std::vector<size_t> order;

        for (size_t b = 1; b < nb; ++b)
        {
            bool peak = novelty[b] >= thresh;

            for (int k = -2; k <= 2 && peak; ++k)
                if (k != 0 && (int) b + k >= 0 && (int) b + k < (int) nb)
                    peak = novelty[b] >= novelty[(size_t) ((int) b + k)];

            if (peak)
                order.push_back (b);
        }

        // Strongest boundaries first, distance >= minLen to all chosen ones
        // and to the end
        std::sort (order.begin(), order.end(), [&] (auto x, auto y) { return novelty[x] > novelty[y]; });
        const bool hasPickup = r.bars.front().pickup;
        std::vector<size_t> cuts { 0 };

        // A pickup is always its own boundary
        if (hasPickup && nb > 1)
            cuts.push_back (1);

        for (auto b : order)
        {
            bool ok = (int) (nb - b) >= minLen;

            for (auto c : cuts)
            {
                const bool afterPickup = hasPickup && c == 1;
                ok = ok && (std::abs ((int) b - (int) c) >= minLen || (afterPickup && (int) b - 1 >= minLen) || (c == 0 && hasPickup));
            }

            if (ok)
                cuts.push_back (b);
        }

        std::sort (cuts.begin(), cuts.end());

        // Split long parts further: in songs with equally loud parts their
        // boundaries sink below the threshold next to the big changes (intro, end)
        // (field test 1: a 58-bar part). Parts over 12
        // bars get their strongest inner boundary (at least minLen bars
        // apart), as long as it lies above a fixed lower limit.
        for (bool split = true; split;)
        {
            split = false;
            auto ends = cuts;
            ends.push_back (nb);

            for (size_t c = 0; c + 1 < ends.size(); ++c)
            {
                auto from = ends[c], to = ends[c + 1];

                if ((int) (to - from) <= (r.grid ? 12 : 8))
                    continue;

                size_t best = 0;
                double bestNov = 0.15;

                for (auto b = from + (size_t) minLen; b + (size_t) minLen <= to; ++b)
                    if (novelty[b] > bestNov)
                    {
                        bestNov = novelty[b];
                        best = b;
                    }

                if (best > 0)
                {
                    cuts.push_back (best);
                    std::sort (cuts.begin(), cuts.end());
                    split = true;
                    break;
                }
            }
        }

        // A repeated 4-bar chord progression followed by a different one
        // is a boundary, even if sound and loudness stay the same
        // (field test 3: chorus and bridge of our own song as one part
        // with 16 bars). Only at phrases (4 bars from the part start): the two
        // blocks before agree in the root per bar by >= 75 %, the one
        // after with the one before by <= 25 %. Noisy chords (real mixes)
        // rarely reach the 75 % — then the novelty above decides.
        if (r.grid && ! key.chords.empty())
        {
            auto rootAt = [&] (size_t b) { auto c = r.bars[b].chord; return c >= 0 && c < (int) key.chords.size() ? key.chords[(size_t) c].root : -1; };
            auto agree = [&] (size_t a, size_t b)
            {
                int same = 0;

                for (size_t i = 0; i < 4; ++i)
                    same += rootAt (a + i) == rootAt (b + i) ? 1 : 0;

                return same / 4.0;
            };

            for (bool split = true; split;)
            {
                split = false;
                auto ends = cuts;
                ends.push_back (nb);

                for (size_t c = 0; c + 1 < ends.size() && ! split; ++c)
                {
                    const auto from = ends[c], to = ends[c + 1];

                    for (auto b = from + 8; b + 4 <= to && ! split; b += 4)
                        if (agree (b - 8, b - 4) >= 0.75 && agree (b - 4, b) <= 0.25)
                        {
                            cuts.push_back (b);
                            std::sort (cuts.begin(), cuts.end());
                            split = true;
                        }
                }
            }
        }

        cuts.push_back (nb);

        // 4. Segments, letters (same chord progression bar by bar and
        //    similar loudness = same part), energy 1..5
        for (size_t c = 0; c + 1 < cuts.size(); ++c)
        {
            Segment seg;
            seg.firstBar = (int) cuts[c];
            seg.numBars = (int) (cuts[c + 1] - cuts[c]);
            seg.start = r.bars[cuts[c]].start;
            seg.end = r.bars[cuts[c + 1] - 1].end;
            double rms = 0.0, dens = 0.0, high = 0.0;

            for (auto b = cuts[c]; b < cuts[c + 1]; ++b)
            {
                rms += r.bars[b].rmsDb;
                dens += r.bars[b].density;
                high += r.bars[b].bandsDb[2];
            }

            seg.rmsDb = rms / seg.numBars;
            seg.density = dens / seg.numBars;
            seg.highDb = high / seg.numBars;
            r.segments.push_back (seg);
        }

        double dMax = 1e-9, hMin = 1e9, hMax = -1e9;
        rmsMin = 1e9;
        rmsMax = -1e9;

        for (auto& sg : r.segments)
        {
            rmsMin = juce::jmin (rmsMin, sg.rmsDb);
            rmsMax = juce::jmax (rmsMax, sg.rmsDb);
            dMax = juce::jmax (dMax, sg.density);
            hMin = juce::jmin (hMin, sg.highDb);
            hMax = juce::jmax (hMax, sg.highDb);
        }

        for (auto& sg : r.segments)
        {
            auto loud = rmsMax > rmsMin ? (sg.rmsDb - rmsMin) / (rmsMax - rmsMin) : 0.5;
            auto hi = hMax > hMin ? (sg.highDb - hMin) / (hMax - hMin) : 0.5;
            auto score = juce::jlimit (0.0, 1.0, 0.6 * loud + 0.2 * (sg.density / dMax) + 0.2 * hi);
            sg.energy = 1 + (int) std::round (4.0 * score);
        }

        auto segSim = [&] (const Segment& x, const Segment& y)
        {
            auto n = juce::jmin (x.numBars, y.numBars);
            double s = 0.0;

            for (int i = 0; i < n; ++i)
            {
                auto& bx = r.bars[(size_t) (x.firstBar + i)];
                auto& by = r.bars[(size_t) (y.firstBar + i)];

                for (size_t p = 0; p < 12; ++p)
                    s += bx.chroma[p] * by.chroma[p];
            }

            return n > 0 ? s / n : 0.0;
        };

        // Root of the chord per bar the same (bar by bar from the
        // part start; without a chord "no chord" counts as the same)
        auto rootOf = [&] (const BarInfo& bi) { return bi.chord >= 0 && bi.chord < (int) key.chords.size() ? key.chords[(size_t) bi.chord].root : -1; };
        auto chordAgree = [&] (const Segment& x, const Segment& y)
        {
            auto n = juce::jmin (x.numBars, y.numBars);
            int same = 0;

            for (int i = 0; i < n; ++i)
                same += rootOf (r.bars[(size_t) (x.firstBar + i)]) == rootOf (r.bars[(size_t) (y.firstBar + i)]) ? 1 : 0;

            return n > 0 ? same / (double) n : 0.0;
        };

        int nextLabel = 0;

        for (size_t i = 0; i < r.segments.size(); ++i)
        {
            auto& sg = r.segments[i];
            sg.label = -1;

            for (size_t j = 0; j < i && sg.label < 0; ++j)
            {
                auto& other = r.segments[j];

                // 0.95: in diatonic songs different parts also lie
                // above 0.9 (same pitch classes, different order). Plus
                // the same chord progression: at least half of the bars
                // with the same root — otherwise in field test 3 verse,
                // chorus and bridge of our own song also lay above 0.95
                // (root the same in 25-42 % of the bars, chorus and chorus 2
                // in 88 %) and a reference was all "chorus"
                if (std::abs (sg.rmsDb - other.rmsDb) < 4.0 && std::abs (sg.energy - other.energy) <= 1 && segSim (sg, other) > 0.95
                    && chordAgree (sg, other) >= 0.5)
                    sg.label = other.label;
            }

            if (sg.label < 0)
                sg.label = nextLabel++;
        }

        // 5. Roles (guess): the loudest recurring part = chorus,
        //    the most frequent other recurring one = verse, single ones at the
        //    start/end with little energy = intro/outro, a single one between
        //    two choruses = bridge, otherwise part (without a chorus every
        //    inner part used to be "bridge")
        // Parts right at the start (after a pickup) and at the end do not count for
        // chorus/verse — an intro that comes back as the outro
        // is no chorus
        std::map<int, int> count, inner;
        std::map<int, double> energy;
        const size_t firstBody = hasPickup ? 2 : 1;

        for (size_t i = 0; i < r.segments.size(); ++i)
        {
            auto& sg = r.segments[i];
            ++count[sg.label];

            if (i >= firstBody && i + 1 < r.segments.size())
            {
                ++inner[sg.label];
                energy[sg.label] += sg.energy;
            }
        }

        int chorus = -1, verse = -1;

        for (auto& [label, n] : inner)
            if (count[label] > 1 && (chorus < 0 || energy[label] / n > energy[chorus] / inner[chorus]))
                chorus = label;

        for (auto& [label, n] : inner)
            if (count[label] > 1 && label != chorus && (verse < 0 || n > inner[verse]))
                verse = label;

        double avgEnergy = 0.0;

        for (auto& sg : r.segments)
            avgEnergy += sg.energy;

        avgEnergy /= (double) r.segments.size();
        int firstChorus = -1, lastChorus = -1;

        for (size_t i = 0; i < r.segments.size(); ++i)
            if (chorus >= 0 && r.segments[i].label == chorus)
            {
                if (firstChorus < 0)
                    firstChorus = (int) i;

                lastChorus = (int) i;
            }

        for (size_t i = 0; i < r.segments.size(); ++i)
        {
            auto& sg = r.segments[i];

            if (sg.label == chorus)
                sg.role = "chorus";
            else if (sg.label == verse)
                sg.role = "verse";
            else if (count[sg.label] > 1 && inner[sg.label] > 0)
                sg.role = "part";
            else if (r.segments.size() == 1)
                sg.role = "main";
            else if (i == 0 && (sg.energy <= avgEnergy || r.bars[(size_t) sg.firstBar].pickup))
                sg.role = r.bars[(size_t) sg.firstBar].pickup ? "pickup" : "intro";
            else if (i + 1 == r.segments.size() && sg.energy <= avgEnergy)
                sg.role = "outro";
            else if (i == 1 && r.segments[0].role == "pickup" && sg.energy <= avgEnergy)
                sg.role = "intro";
            else if (firstChorus < (int) i && (int) i < lastChorus)
                sg.role = "bridge";
            else
                sg.role = "part";
        }

        r.valid = true;
        return r;
    }

    std::vector<DrumHit> detectDrumHits (const MonoAudio& a, double sensitivity)
    {
        std::vector<DrumHit> hits;

        if (a.samples.size() < 2048 || a.sampleRate <= 0.0)
            return hits;

        // Flux per frequency bin (log1p, against the maximum of the two frames
        // before), summed per band: kick 35–150 Hz, snare 1–4.5 kHz (its
        // noise — around 200 Hz the sweep of a kick runs), hi-hat from 6 kHz.
        // Per bin instead of band energy: a hit into decaying material
        // (hat after snare, kick into the kick before) stands out this way.
        constexpr int order = 9, size = 1 << order, hop = 64;
        const double binHz = a.sampleRate / size, fps = a.sampleRate / hop;
        const double bands[3][2] = { { 35.0, 150.0 }, { 1000.0, 4500.0 }, { 6000.0, 0.47 * a.sampleRate } };
        const double onsetDelay = 0.4 * size / a.sampleRate;   // rise appears before the hit
        const double norm = size / 4.0;
        const int bins = size / 2 + 1;
        std::array<std::vector<float>, 3> flux;
        std::vector<float> prev ((size_t) bins, 0.0f), prev2 ((size_t) bins, 0.0f), cur ((size_t) bins);
        int frame = 0;

        forEachFrame (a, order, hop, [&] (int, const float* mag)
        {
            std::array<double, 3> f {};

            for (int b = 1; b < bins; ++b)
            {
                cur[(size_t) b] = (float) std::log1p (1000.0 * mag[b] / norm);
                auto hz = b * binHz;
                auto d = frame < 2 ? 0.0f : juce::jmax (0.0f, cur[(size_t) b] - juce::jmax (prev[(size_t) b], prev2[(size_t) b]));

                for (int k = 0; k < 3; ++k)
                    if (hz >= bands[k][0] && hz <= bands[k][1])
                        f[(size_t) k] += d;
            }

            for (int k = 0; k < 3; ++k)
                flux[(size_t) k].push_back ((float) f[(size_t) k]);

            std::swap (prev2, prev);
            std::swap (prev, cur);
            ++frame;
        });

        const int n = (int) flux[0].size();

        // Normalization per band: 95th percentile of the clear peaks (>= 10 % of the largest)
        std::array<std::vector<float>, 3> r;

        for (int k = 0; k < 3; ++k)
        {
            auto& f = flux[(size_t) k];
            std::vector<float> peaks;

            for (int t = 1; t + 1 < n; ++t)
                if (f[(size_t) t] > 0.0f && f[(size_t) t] >= f[(size_t) t - 1] && f[(size_t) t] > f[(size_t) t + 1])
                    peaks.push_back (f[(size_t) t]);

            float ref = 1.0f;

            if (! peaks.empty())
            {
                auto mx = *std::max_element (peaks.begin(), peaks.end());
                peaks.erase (std::remove_if (peaks.begin(), peaks.end(), [mx] (float v) { return v < 0.1f * mx; }), peaks.end());
                std::sort (peaks.begin(), peaks.end());
                ref = juce::jmax (1e-6f, peaks[(size_t) (0.95 * (double) (peaks.size() - 1))]);
            }

            r[(size_t) k].resize ((size_t) n);

            for (int t = 0; t < n; ++t)
                r[(size_t) k][(size_t) t] = f[(size_t) t] / ref;
        }

        // Events: local maxima of the sum (+-25 ms); per event compare the
        // bands — snare: mids clearly above highs and lows;
        // kick: lows with attack click in the mids (a bass tone has none);
        // hi-hat: highs at least 40 % of the mids (also together with snare)
        const int near = (int) std::round (0.025 * fps), minGap = (int) std::round (0.05 * fps);
        const float scale = (float) (1.0 / juce::jlimit (0.25, 4.0, sensitivity));
        std::vector<float> total ((size_t) n);

        for (int t = 0; t < n; ++t)
            total[(size_t) t] = r[0][(size_t) t] + r[1][(size_t) t] + r[2][(size_t) t];

        auto at = [&] (int k, int t)
        {
            float m = 0.0f;

            for (int d = -3; d <= 3; ++d)
                if (t + d >= 0 && t + d < n)
                    m = juce::jmax (m, r[(size_t) k][(size_t) (t + d)]);

            return m;
        };

        std::array<int, 3> last { -minGap, -minGap, -minGap };
        const int noteOf[3] = { 36, 38, 42 };

        for (int t = 1; t + 1 < n; ++t)
        {
            if (total[(size_t) t] < 0.25f * scale)
                continue;

            bool peak = true;

            for (int d = -near; d <= near && peak; ++d)
                if (d != 0 && t + d >= 0 && t + d < n && total[(size_t) (t + d)] > total[(size_t) t])
                    peak = false;

            if (! peak)
                continue;

            const float lo = at (0, t), mi = at (1, t), hi = at (2, t);
            const bool is[3] = { lo >= 0.35f * scale && lo >= 0.5f * mi && mi >= 0.25f * lo,
                                 mi >= 0.5f * scale && mi >= 1.4f * hi && mi >= 1.8f * lo,
                                 hi >= 0.35f * scale && hi >= 0.4f * mi };
            const float strength[3] = { lo, mi, hi };

            for (int k = 0; k < 3; ++k)
                if (is[k] && t - last[(size_t) k] >= minGap)
                {
                    hits.push_back ({ juce::jmax (0.0, t / fps + onsetDelay), noteOf[k], juce::jlimit (0.0, 1.0, (double) strength[k] / 1.5) });
                    last[(size_t) k] = t;
                }
        }

        std::sort (hits.begin(), hits.end(), [] (auto& x, auto& y) { return x.time < y.time || (x.time == y.time && x.note < y.note); });
        return hits;
    }
}
