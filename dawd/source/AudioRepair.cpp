#include "AudioRepair.h"
#include "Progress.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>
#include <random>

namespace dawd::repair
{
    namespace
    {
        using Vec = std::vector<double>;

        // Model from autocorrelation r[0..p] (Levinson-Durbin):
        // e[n] = sum a[k] x[n - k], a[0] = 1
        Vec levinson (const Vec& r, int p)
        {
            Vec a ((size_t) p + 1, 0.0), next;
            a[0] = 1.0;

            if (r[0] <= 0.0)
                return a;

            double err = r[0];

            for (int m = 1; m <= p && err > r[0] * 1.0e-12; ++m)
            {
                double acc = 0.0;

                for (int k = 0; k < m; ++k)
                    acc += a[(size_t) k] * r[(size_t) (m - k)];

                const double refl = -acc / err;
                next = a;

                for (int k = 1; k <= m; ++k)
                    next[(size_t) k] = a[(size_t) k] + refl * a[(size_t) (m - k)];

                a.swap (next);
                err *= 1.0 - refl * refl;
            }

            return a;
        }

        // Adds the autocorrelation of x[from, to), Hann-windowed
        void addAutocorrelation (const float* x, int from, int to, Vec& r)
        {
            const int n = to - from;

            if (n < (int) r.size() * 2)
                return;

            Vec w ((size_t) n);

            for (int i = 0; i < n; ++i)
                w[(size_t) i] = x[from + i] * (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * (i + 0.5) / n));

            for (size_t k = 0; k < r.size(); ++k)
                for (int i = (int) k; i < n; ++i)
                    r[k] += w[(size_t) i] * w[(size_t) i - k];
        }

        // Burg's method: always stable, keeps held tones over a long way
        Vec burg (const Vec& x, int p)
        {
            Vec f = x, b = x, a ((size_t) p + 1, 0.0), next;
            a[0] = 1.0;
            const int n = (int) x.size();
            double first = 0.0;

            for (double v : x)
                first += v * v;

            for (int m = 1; m <= p; ++m)
            {
                double num = 0.0, den = 0.0;

                for (int i = m; i < n; ++i)
                {
                    num += f[(size_t) i] * b[(size_t) i - 1];
                    den += f[(size_t) i] * f[(size_t) i] + b[(size_t) i - 1] * b[(size_t) i - 1];
                }

                if (den <= first * 1.0e-13 || den <= 1.0e-20)
                    break;

                const double refl = -2.0 * num / den;

                for (int i = n - 1; i >= m; --i)
                {
                    const double fi = f[(size_t) i], bi = b[(size_t) i - 1];
                    f[(size_t) i] = fi + refl * bi;
                    b[(size_t) i] = bi + refl * fi;
                }

                next = a;

                for (int k = 1; k <= m; ++k)
                    next[(size_t) k] = a[(size_t) k] + refl * a[(size_t) (m - k)];

                a.swap (next);
            }

            return a;
        }

        // count samples that follow x
        Vec carryOn (const Vec& x, int count)
        {
            Vec out ((size_t) count, 0.0);
            const int p = juce::jmin (1000, (int) x.size() / 3);

            if (p < 8)
                return out;

            const auto a = burg (x, p);
            Vec y (x.end() - p, x.end());
            y.reserve ((size_t) (p + count));

            for (int i = 0; i < count; ++i)
            {
                double v = 0.0;
                const auto end = y.size();

                for (int k = 1; k <= p; ++k)
                    v -= a[(size_t) k] * y[end - (size_t) k];

                y.push_back (v);
                out[(size_t) i] = v;
            }

            return out;
        }

        Vec hann (int n)
        {
            Vec w ((size_t) n);

            for (int i = 0; i < n; ++i)
                w[(size_t) i] = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * i / n);

            return w;
        }

        // Mean power per bin of the frames in x[from, to); empty = no room
        Vec meanPower (const float* x, int from, int to, int order)
        {
            const int size = 1 << order;

            if (to - from < size)
                return {};

            juce::dsp::FFT fft (order);
            const auto w = hann (size);
            std::vector<float> d ((size_t) size * 2);
            Vec p ((size_t) size / 2 + 1, 0.0);
            int frames = 0;

            for (int s = from; s + size <= to; s += size / 4, ++frames)
            {
                std::fill (d.begin(), d.end(), 0.0f);

                for (int i = 0; i < size; ++i)
                    d[(size_t) i] = (float) (x[s + i] * w[(size_t) i]);

                fft.performFrequencyOnlyForwardTransform (d.data());

                for (size_t k = 0; k < p.size(); ++k)
                    p[k] += (double) d[k] * d[k];
            }

            for (auto& v : p)
                v /= frames;

            return p;
        }

        // The noise the two models lose on the way: measured power around the
        // region minus the power of the fill, as shaped noise added to fill
        void addNoise (const float* x, int total, int start, int end, Vec& fill)
        {
            const int len = end - start;
            const int order = len < 4096 ? 10 : 11, size = 1 << order, hop = size / 4;
            const int around = size * 4;
            auto before = meanPower (x, juce::jmax (0, start - around), start, order);
            auto after = meanPower (x, end, juce::jmin (total, end + around), order);

            if (before.empty() && after.empty())
                return;

            if (before.empty()) before = after;
            if (after.empty())  after = before;

            juce::dsp::FFT fft (order);
            const auto w = hann (size);
            std::vector<float> f ((size_t) size * 2), n ((size_t) size * 2);
            Vec noise ((size_t) len, 0.0);
            std::mt19937 rng (12345u + (unsigned) start);   // the same render every time
            std::uniform_real_distribution<float> flat (-1.0f, 1.0f);
            std::vector<float> white ((size_t) (len + 2 * size));

            for (auto& v : white)
                v = flat (rng);

            // Power of the white noise per bin under the window
            const double whitePower = size * 0.375 / 3.0;

            for (int s = -size + hop; s < len; s += hop)
            {
                std::fill (f.begin(), f.end(), 0.0f);
                std::fill (n.begin(), n.end(), 0.0f);

                for (int i = 0; i < size; ++i)
                {
                    const int at = s + i, abs = start + at;
                    const double v = at >= 0 && at < len ? fill[(size_t) at] : abs >= 0 && abs < total ? (double) x[abs] : 0.0;
                    f[(size_t) i] = (float) (v * w[(size_t) i]);
                    n[(size_t) i] = (float) (white[(size_t) (at + size)] * w[(size_t) i]);
                }

                fft.performFrequencyOnlyForwardTransform (f.data());
                fft.performRealOnlyForwardTransform (n.data());
                const double pos = juce::jlimit (0.0, 1.0, (s + size * 0.5) / len);

                for (int k = 0; k <= size / 2; ++k)
                {
                    const auto i = (size_t) k;
                    const double want = std::exp ((1.0 - pos) * std::log (before[i] + 1.0e-12) + pos * std::log (after[i] + 1.0e-12));
                    double have = 0.0;

                    for (int j = juce::jmax (0, k - 1); j <= juce::jmin (size / 2, k + 1); ++j)
                        have = juce::jmax (have, (double) f[(size_t) j] * f[(size_t) j]);

                    // A held tone a little below its level gets no noise
                    const double g = have < want * 0.5 ? std::sqrt ((want - have) / whitePower) : 0.0;
                    n[i * 2] *= (float) g;
                    n[i * 2 + 1] *= (float) g;
                }

                fft.performRealOnlyInverseTransform (n.data());

                // Hann twice at a quarter hop sums to 1.5
                for (int i = juce::jmax (0, -s); i < size && s + i < len; ++i)
                    noise[(size_t) (s + i)] += n[(size_t) i] * w[(size_t) i] / 1.5;
            }

            const int fade = juce::jmin (128, len / 2);

            for (int i = 0; i < len; ++i)
                fill[(size_t) i] += noise[(size_t) i] * juce::jmin (1.0, (double) juce::jmin (i + 1, len - i) / juce::jmax (1, fade));
        }

        // Zero-phase band pass with soft edges, over the whole buffer
        void bandPass (std::vector<float>& d, int order, double sampleRate, double fLow, double fHigh)
        {
            const int size = 1 << order;
            juce::dsp::FFT fft (order);
            fft.performRealOnlyForwardTransform (d.data());
            auto edge = [] (double f, double at, double width)
            {
                const double x = juce::jlimit (0.0, 1.0, (f - at) / width + 0.5);
                return 0.5 - 0.5 * std::cos (juce::MathConstants<double>::pi * x);
            };

            for (int k = 0; k <= size / 2; ++k)
            {
                const double f = k * sampleRate / size;
                double g = 1.0;

                if (fLow > 0.0)
                    g *= edge (f, fLow, juce::jmax (30.0, fLow * 0.05));

                if (fHigh > 0.0)
                    g *= 1.0 - edge (f, fHigh, juce::jmax (30.0, fHigh * 0.05));

                d[(size_t) k * 2] *= (float) g;
                d[(size_t) k * 2 + 1] *= (float) g;
            }

            fft.performRealOnlyInverseTransform (d.data());
        }

        double medianOf (std::vector<float>& v)
        {
            if (v.empty())
                return 0.0;

            auto mid = v.begin() + (long) v.size() / 2;
            std::nth_element (v.begin(), mid, v.end());
            return *mid;
        }
    }

    namespace
    {
        // The hard start or end of a note is a jump too, but there the level
        // changes by more than what a repair would take away
        bool isNoteStart (const float* x, int n, const Click& c, int side)
        {
            constexpr int context = 2048;
            const int from = juce::jmax (0, c.start - context), to = juce::jmin (n, c.end + context);
            juce::AudioBuffer<float> part (1, to - from);
            part.copyFrom (0, 0, x + from, to - from);
            repairClick (part, c.start - from, c.end - from);
            float change = 0.0f;

            for (int i = c.start; i < c.end; ++i)
                change = juce::jmax (change, std::abs (part.getSample (0, i - from) - x[i]));

            auto rms = [&] (int a, int b)
            {
                double sum = 0.0;
                a = juce::jmax (0, a);
                b = juce::jmin (n, b);

                for (int i = a; i < b; ++i)
                    sum += (double) x[i] * x[i];

                return std::sqrt (sum / juce::jmax (1, b - a));
            };

            return change < std::abs (rms (c.end, c.end + side) - rms (c.start - side, c.start));
        }

        // The edges of a saw or square wave stick out as well, but they come
        // back at the same distance: four in a row with a height like this one
        bool isWaveEdge (const std::vector<float>& error, int at, int ms)
        {
            const int n = (int) error.size(), lo = juce::jmax (0, at - 130 * ms), hi = juce::jmin (n, at + 130 * ms);
            int top = at;

            for (int i = at; i < juce::jmin (n, at + 3 * ms); ++i)
                if (error[(size_t) i] > error[(size_t) top])
                    top = i;

            // Peaks around, at least 1 ms apart
            std::vector<int> peaks;
            const float least = error[(size_t) top] * 0.25f;

            for (int i = lo; i < hi; ++i)
                if (error[(size_t) i] >= least)
                {
                    if (! peaks.empty() && i - peaks.back() < ms)
                    {
                        if (error[(size_t) i] > error[(size_t) peaks.back()])
                            peaks.back() = i;
                    }
                    else
                        peaks.push_back (i);
                }

            auto isPeak = [&] (double t, double tolerance)
            {
                auto it = std::lower_bound (peaks.begin(), peaks.end(), t - tolerance);
                return it != peaks.end() && *it <= t + tolerance;
            };

            for (int other : peaks)
            {
                const int d = std::abs (other - top);

                if (d < ms || d > 40 * ms)   // down to 25 Hz
                    continue;

                const double tolerance = juce::jmax (0.2 * ms, 0.02 * d);
                int row = 1;

                for (int k = 1; k <= 3 && isPeak (top + (double) k * d, tolerance); ++k) ++row;
                for (int k = 1; k <= 3 && isPeak (top - (double) k * d, tolerance); ++k) ++row;

                if (row >= 4)
                    return true;
            }

            return false;
        }
    }

    std::vector<Click> findClicks (const juce::AudioBuffer<float>& audio, double sampleRate, double sensitivity)
    {
        constexpr int p = 32, block = 2048;
        const int n = audio.getNumSamples();
        std::vector<Click> hits, out;

        if (n < block)
            return out;

        // 0 -> 40, 0.5 -> 16, 1 -> 6.4 times the residual around
        const double limit = 40.0 * std::pow (0.16, juce::jlimit (0.0, 1.0, sensitivity));
        const int ms = juce::jmax (1, (int) std::lround (sampleRate / 1000.0));
        const int longest = 6 * ms, side = 12 * ms;
        constexpr double quietest = 1.0e-5;   // -100 dBFS

        for (int c = 0; c < audio.getNumChannels(); ++c)
        {
            const float* x = audio.getReadPointer (c);

            // What a model cannot predict at a sample, from the samples before
            // it (dir 1) or after it (dir -1)
            auto errorAt = [&] (const Vec& a, int i, int dir)
            {
                double e = 0.0;

                for (int k = 0; k <= p; ++k)
                    if (const int at = i - dir * k; at >= 0 && at < n)
                        e += a[(size_t) k] * x[at];

                return (float) std::abs (e);
            };

            auto modelOf = [&] (int from, int to)
            {
                Vec r ((size_t) p + 1, 0.0);
                addAutocorrelation (x, juce::jmax (0, from), juce::jmin (n, to), r);
                r[0] *= 1.0 + 1.0e-7;
                return levinson (r, p);
            };

            auto sigma = [] (std::vector<float> v) { return medianOf (v) / 0.6745; };

            // First look, one model per block: which samples stick out?
            std::vector<float> error ((size_t) n, 0.0f);

            const auto share = [&] (double of) { return (c + of) / audio.getNumChannels(); };

            for (int s = 0; s < n; s += block / 2)
            {
                if (s % (block * 64) == 0)
                    progress::at (share (0.6 * s / n));

                const int from = juce::jlimit (0, n - block, s - block / 4);
                const auto a = modelOf (from, from + block);

                for (int i = juce::jmax (p, s); i < juce::jmin (n, s + block / 2); ++i)
                    error[(size_t) i] = errorAt (a, i, 1);
            }

            const int step = 4 * ms;
            std::vector<double> med;

            for (int s = 0; s < n; s += step)
            {
                if (s % (step * 1024) == 0)
                    progress::at (share (0.6 + 0.1 * s / n));

                med.push_back (sigma ({ error.begin() + s, error.begin() + juce::jmin (n, s + step) }));
            }

            // At the ends of the file there is nothing to compare with
            int counted = 0;

            for (int i = side; i < n - longest - side; ++i)
            {
                if (i >= counted)
                {
                    progress::at (share (0.7 + 0.3 * i / n));
                    counted = i + 65536;
                }

                const int m = i / step;
                std::vector<float> near;

                if (error[(size_t) i] < 5.0 * quietest)
                    continue;

                for (int k = juce::jmax (0, m - 3); k <= juce::jmin ((int) med.size() - 1, m + 3); ++k)
                    if (k != m)
                        near.push_back ((float) med[(size_t) k]);

                if (error[(size_t) i] < 0.5 * limit * juce::jmax (quietest, medianOf (near)))
                    continue;

                if (isWaveEdge (error, i, ms))
                {
                    i += ms;
                    continue;
                }

                // Second look with the models of the clean sound on each side.
                // The one from before must fit after the place too: the start
                // of a new note does not follow from what was before it
                const auto before = modelOf (i - ms - block, i - ms);
                const auto after = modelOf (i + longest, i + longest + block);
                const int lo = juce::jmax (0, i - side), hi = juce::jmin (n, i + longest + side);
                int first = -1, last = -1;
                bool over = true;

                auto look = [&] (const Vec& a, int dir)
                {
                    std::vector<float> e, left, right;

                    for (int j = lo; j < hi; ++j)
                    {
                        e.push_back (errorAt (a, j, dir));

                        if (j < i - ms - (dir < 0 ? p : 0))               left.push_back (e.back());
                        else if (j >= i + longest + (dir > 0 ? p : 0))    right.push_back (e.back());
                    }

                    const double around = juce::jmax (quietest, sigma (left), sigma (right));
                    double strength = 0.0;

                    for (int j = juce::jmax (lo, i - ms); j < juce::jmin (hi, i + longest); ++j)
                        strength = juce::jmax (strength, e[(size_t) (j - lo)] / around);

                    // Its borders: a loud click rings on far below its height
                    const double border = juce::jmax (limit, strength * 0.01) * around;

                    for (int j = juce::jmax (lo, i - ms); j < juce::jmin (hi, i + longest); ++j)
                        if (e[(size_t) (j - lo)] >= border)
                        {
                            if (dir > 0 && first < 0) first = j;
                            if (dir < 0)              last = j;
                        }

                    // Still high at the end of the window: not a click
                    for (int j = i + longest - ms; j < juce::jmin (hi, i + longest); ++j)
                        over = over && e[(size_t) (j - lo)] < juce::jmax (limit, strength * 0.1) * around;

                    return strength;
                };

                const double fromBefore = look (before, 1), fromAfter = look (after, -1);
                const double top = juce::jmin (fromBefore, fromAfter);

                if (top < limit || first < 0 || last < 0 || ! over)
                    continue;

                // A jump has no width of its own: smooth over 1 ms
                const int pad = last < first ? ms : juce::jmax (2, ms / 12);
                const int from = juce::jmin (first, last), to = juce::jmax (first, last);
                const Click click { juce::jmax (0, from - pad), juce::jmin (n, to + 1 + pad), top };
                i = juce::jmax (i, to + p);

                if (! isNoteStart (x, n, click, side))
                    hits.push_back (click);
            }
        }

        std::sort (hits.begin(), hits.end(), [] (const Click& a, const Click& b) { return a.start < b.start; });

        for (auto& h : hits)
        {
            if (! out.empty() && h.start <= out.back().end + ms / 2)
            {
                out.back().end = juce::jmax (out.back().end, h.end);
                out.back().strength = juce::jmax (out.back().strength, h.strength);
            }
            else
                out.push_back (h);
        }

        return out;
    }

    void repairClick (juce::AudioBuffer<float>& audio, int start, int end)
    {
        const int n = audio.getNumSamples();
        start = juce::jmax (0, start);
        end = juce::jmin (n, end);
        const int len = end - start;

        if (len <= 0)
            return;

        constexpr int context = 2048;

        for (int c = 0; c < audio.getNumChannels(); ++c)
        {
            float* x = audio.getWritePointer (c);
            const int from = juce::jmax (0, start - context), to = juce::jmin (n, end + context);
            const int p = juce::jmin (80, juce::jmax (start - from, to - end) / 4);
            Vec r ((size_t) p + 1, 0.0);
            addAutocorrelation (x, from, start, r);
            addAutocorrelation (x, end, to, r);

            if (p < 4 || r[0] <= 1.0e-12)
            {
                // Silence around it
                for (int i = start; i < end; ++i)
                    x[i] = 0.0f;

                continue;
            }

            r[0] *= 1.0 + 1.0e-9;
            const auto a = levinson (r, p);

            // b[k] = sum a[i] a[i + k]; minimising the model error over the
            // unknown samples gives a banded symmetric system
            Vec b ((size_t) p + 1, 0.0);

            for (int k = 0; k <= p; ++k)
                for (int i = 0; i + k <= p; ++i)
                    b[(size_t) k] += a[(size_t) i] * a[(size_t) (i + k)];

            Vec rhs ((size_t) len, 0.0);

            for (int i = 0; i < len; ++i)
                for (int k = -p; k <= p; ++k)
                {
                    const int at = start + i + k;

                    if ((at < start || at >= end) && at >= 0 && at < n)
                        rhs[(size_t) i] -= b[(size_t) std::abs (k)] * x[at];
                }

            // Cholesky within the band
            std::vector<Vec> l ((size_t) len, Vec ((size_t) p + 1, 0.0));   // l[i][k] = L(i, i - k)

            for (int i = 0; i < len; ++i)
                for (int j = juce::jmax (0, i - p); j <= i; ++j)
                {
                    double s = b[(size_t) (i - j)];

                    for (int k = juce::jmax (0, i - p); k < j; ++k)
                        s -= l[(size_t) i][(size_t) (i - k)] * l[(size_t) j][(size_t) (j - k)];

                    l[(size_t) i][(size_t) (i - j)] = i == j ? std::sqrt (juce::jmax (1.0e-12, s)) : s / l[(size_t) j][0];
                }

            for (int i = 0; i < len; ++i)
            {
                for (int k = 1; k <= juce::jmin (p, i); ++k)
                    rhs[(size_t) i] -= l[(size_t) i][(size_t) k] * rhs[(size_t) (i - k)];

                rhs[(size_t) i] /= l[(size_t) i][0];
            }

            for (int i = len; --i >= 0;)
            {
                for (int k = 1; k <= p && i + k < len; ++k)
                    rhs[(size_t) i] -= l[(size_t) (i + k)][(size_t) k] * rhs[(size_t) (i + k)];

                rhs[(size_t) i] /= l[(size_t) i][0];
            }

            for (int i = 0; i < len; ++i)
                x[start + i] = (float) rhs[(size_t) i];
        }
    }

    void repairRegion (juce::AudioBuffer<float>& audio, double sampleRate, int start, int end, double fLow, double fHigh)
    {
        const int n = audio.getNumSamples();
        start = juce::jmax (0, start);
        end = juce::jmin (n, end);
        const int len = end - start;

        if (len <= 0)
            return;

        const bool toTop = fHigh <= 0.0 || fHigh >= sampleRate * 0.5;
        const bool whole = fLow <= 0.0 && toTop;
        constexpr int context = 8192;

        for (int c = 0; c < audio.getNumChannels(); ++c)
        {
            float* x = audio.getWritePointer (c);
            Vec before (x + juce::jmax (0, start - context), x + start);
            Vec after (x + end, x + juce::jmin (n, end + context));
            std::reverse (after.begin(), after.end());
            auto fwd = carryOn (before, len);
            auto bwd = carryOn (after, len);
            Vec fill ((size_t) len);

            // One side only at the start or end of the file
            const bool hasBefore = before.size() >= 64, hasAfter = after.size() >= 64;

            for (int i = 0; i < len; ++i)
            {
                const double t = (i + 0.5) / len;
                const double g = ! hasAfter ? 0.0 : ! hasBefore ? 1.0 : 0.5 - 0.5 * std::cos (juce::MathConstants<double>::pi * t);
                fill[(size_t) i] = (1.0 - g) * fwd[(size_t) i] + g * bwd[(size_t) (len - 1 - i)];
            }

            addNoise (x, n, start, end, fill);

            if (whole)
            {
                for (int i = 0; i < len; ++i)
                    x[start + i] = (float) fill[(size_t) i];

                continue;
            }

            // Only the band: the difference goes through a band pass
            const int pad = (int) (0.1 * sampleRate);
            int order = 10;

            while ((1 << order) < len + 2 * pad)
                ++order;

            std::vector<float> d ((size_t) 2 << order, 0.0f);

            for (int i = 0; i < len; ++i)
                d[(size_t) (pad + i)] = (float) (fill[(size_t) i] - x[start + i]);

            bandPass (d, order, sampleRate, fLow, toTop ? 0.0 : fHigh);

            for (int i = juce::jmax (0, start - pad); i < juce::jmin (n, end + pad); ++i)
                x[i] += d[(size_t) (i - start + pad)];
        }
    }
}
