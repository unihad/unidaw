#pragma once

// Plate reverb without engine or JUCE dependencies, for the built-in "Sheen".
//
// Both inputs are summed, go through Bass Cut and feed two parts:
//
//  - The head: the first quarter second, the same for every Fade. A steel
//    sheet answers at once and densely, the treble first, the bass some
//    20 ms later. The head is noise from a fixed seed, shaped per octave
//    band with the envelope in Tuning, and convolved with the input in
//    blocks (the first block directly, so there is no latency).
//  - The tail: 16 delay lines with a lossless feedback matrix, fed after
//    75 ms through short random taps per line. A chain of
//    gentle shelves per line sets how fast each octave fades.
//
// The fade time per octave is a table over the Fade knob (Tuning::fade):
// up to about five seconds a damper shapes it, above that the whole curve
// grows with the knob, at the end only the treble still fades.
// Drift moves the delay lines a little and costs some treble.

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <vector>

#include "SheenTuning.h"

namespace dawd::sheen
{
    constexpr double pi = 3.14159265358979323846;
    constexpr int bands = 12;
    constexpr int lines = 16;
    constexpr int headSteps = 10;
    constexpr int fadeSteps = 17;
    constexpr double shortestFade = 0.5, longestFade = 64.0;   // seconds on the knob; the upper end is endless

    using Bands = std::array<double, bands>;

    // Octave bands of the tables; the last three are closer together
    constexpr Bands bandHz { 31.5, 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 11500.0, 15500.0, 19500.0 };

    inline Tuning& tuning() { static Tuning t; return t; }

    struct Settings
    {
        double fade = 0.37;       // 0..1 along the knob, 1 = endless
        double bassCutHz = 20.0;
        bool drift = false;
        double blend = 1.0;       // 0..1
    };

    inline double fadeSeconds (double knob)   { return shortestFade * std::pow (longestFade / shortestFade, knob); }
    inline double fadeKnob (double seconds)   { return std::log (seconds / shortestFade) / std::log (longestFade / shortestFade); }

    // Random numbers that are the same on every machine
    struct Random
    {
        uint64_t state;
        explicit Random (uint64_t seed) : state (seed) {}

        uint64_t next()      // splitmix64
        {
            uint64_t z = (state += 0x9e3779b97f4a7c15ull);
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
            return z ^ (z >> 31);
        }

        double uniform()     { return (double) (next() >> 11) * 0x1.0p-53; }
        double normal()      { return std::sqrt (-2.0 * std::log (1.0 - uniform())) * std::cos (2.0 * pi * uniform()); }
    };

    // Complex FFT, size a power of two
    template <typename T>
    class Fft
    {
    public:
        void prepare (int n)
        {
            size = n;
            twiddles.resize ((size_t) n / 2);
            order.resize ((size_t) n);

            for (int i = 0; i < n / 2; ++i)
                twiddles[(size_t) i] = std::polar ((T) 1, (T) (-2.0 * pi * i / n));

            for (int i = 1, j = 0; i < n; ++i)
            {
                int bit = n >> 1;
                for (; j & bit; bit >>= 1)
                    j ^= bit;
                j ^= bit;
                order[(size_t) i] = j;
            }
        }

        void run (std::complex<T>* x) const
        {
            for (int i = 1; i < size; ++i)
                if (i < order[(size_t) i])
                    std::swap (x[i], x[order[(size_t) i]]);

            for (int len = 2; len <= size; len <<= 1)
                for (int i = 0, step = size / len; i < size; i += len)
                    for (int k = 0; k < len / 2; ++k)
                    {
                        const auto w = twiddles[(size_t) (k * step)], b = x[i + k + len / 2];
                        const std::complex<T> v (b.real() * w.real() - b.imag() * w.imag(), b.real() * w.imag() + b.imag() * w.real());
                        x[i + k + len / 2] = x[i + k] - v;
                        x[i + k] += v;
                    }
        }

        // Without the factor 1 / size
        void runBack (std::complex<T>* x) const
        {
            for (int i = 0; i < size; ++i) x[i] = std::conj (x[i]);
            run (x);
            for (int i = 0; i < size; ++i) x[i] = std::conj (x[i]);
        }

        int size = 0;

    private:
        std::vector<std::complex<T>> twiddles;
        std::vector<int> order;
    };

    // High pass, 12 dB per octave, no peak (state variable filter)
    struct HighPass
    {
        double a = 0.0, b = 0.0;

        static double tuned (double hz, double rate)   { return std::tan (pi * std::clamp (hz, 1.0, rate * 0.45) / rate); }

        double process (double x, double g)
        {
            constexpr double k = 1.4142135623730951;
            const double high = (x - (k + g) * a - b) / (1.0 + g * (g + k));
            const double va = g * high, band = va + a, vb = g * band, low = vb + b;
            a = band + va;
            b = low + vb;
            return high;
        }
    };

    // Curve in dB over the bands as a gain and a chain of first-order
    // shelves between neighbouring bands; `n` lanes run side by side.
    template <int n>
    class ShelfChain
    {
    public:
        void prepare (double rate)
        {
            for (int b = 0; b < bands - 1; ++b)
            {
                // Tuning is fitted at 44.1 kHz: the same analogue corner at every rate
                const double hz = std::sqrt (bandHz[(size_t) b] * bandHz[(size_t) b + 1]);
                corner[(size_t) b] = std::tan (pi * hz / 44100.0) * 44100.0 / rate;
            }

            reset();
        }

        void reset()   { state = {}; }

        // gains: factor per band and lane; reached after `steps` samples
        void set (const std::array<std::array<double, n>, bands>& gains, int steps)
        {
            for (int l = 0; l < n; ++l)
            {
                aim (0, l, gains[0][(size_t) l], steps);

                for (int b = 1; b < bands; ++b)
                    aim (b, l, gains[(size_t) b][(size_t) l] / gains[(size_t) b - 1][(size_t) l], steps);
            }

            left = steps;

            if (steps <= 0)
                settle();
        }

        void process (std::array<double, n>& x)
        {
            if (left > 0)
            {
                if (--left == 0)
                    settle();
                else
                    for (int b = 0; b < bands; ++b)
                        for (int l = 0; l < n; ++l)
                        {
                            gain[(size_t) b][(size_t) l] += slope[(size_t) b][(size_t) l];
                            coef[(size_t) b][(size_t) l] += coefSlope[(size_t) b][(size_t) l];
                        }
            }

            auto v = x;      // a local copy, so the compiler runs the lanes side by side

            for (int l = 0; l < n; ++l)
                v[(size_t) l] *= gain[0][(size_t) l];

            for (size_t b = 1; b < (size_t) bands; ++b)
            {
                auto s = state[b - 1];

                for (size_t l = 0; l < (size_t) n; ++l)
                {
                    const double d = (v[l] - s[l]) * coef[b][l], low = d + s[l];
                    s[l] = low + d;
                    v[l] = low + gain[b][l] * (v[l] - low);
                }

                state[b - 1] = s;
            }

            x = v;
        }

    private:
        using Grid = std::array<std::array<double, n>, bands>;
        std::array<double, bands> corner {};
        Grid state {}, gain {}, target {}, slope {}, coef {}, coefTarget {}, coefSlope {};
        int left = 0;

        void settle()
        {
            gain = target;
            coef = coefTarget;
        }

        // Pole and zero lie at the same distance from the corner, so a step up
        // and the same step down cancel: no band of a loop can gain.
        void aim (int b, int l, double value, int steps)
        {
            if (b > 0)
            {
                const double g = corner[(size_t) b - 1] * std::sqrt (value);
                coefTarget[(size_t) b][(size_t) l] = g / (1.0 + g);
                coefSlope[(size_t) b][(size_t) l] = steps > 0 ? (coefTarget[(size_t) b][(size_t) l] - coef[(size_t) b][(size_t) l]) / steps : 0.0;
            }

            target[(size_t) b][(size_t) l] = value;
            slope[(size_t) b][(size_t) l] = steps > 0 ? (value - gain[(size_t) b][(size_t) l]) / steps : 0.0;
        }
    };

    // The two sides of the head: noise from the seed with the envelope of Tuning
    inline std::array<std::vector<float>, 2> makeHead (double rate)
    {
        const auto& t = tuning();
        const int length = (int) std::ceil (t.headMs.back() / 1000.0 * rate);
        int size = 1;
        while (size < length * 2)
            size *= 2;

        Fft<double> fft;
        fft.prepare (size);
        std::array<std::vector<std::complex<double>>, 2> noise;
        Random random ((uint64_t) t.headSeed);

        for (auto& n : noise)
            n.assign ((size_t) size, 0.0);

        // a margin before the start, so the band filters do not fade in
        const int lead = (size - length) / 2;

        for (int i = 0; i < size; ++i)
            for (auto& n : noise)
                n[(size_t) i] = random.normal();

        for (auto& n : noise)
            fft.run (n.data());

        std::array<std::vector<float>, 2> out;
        for (auto& o : out)
            o.assign ((size_t) length, 0.0f);

        std::vector<double> sum0 ((size_t) length, 0.0), sum1 ((size_t) length, 0.0);

        for (int b = 0; b < bands; ++b)
        {
            std::array<std::vector<std::complex<double>>, 2> band { noise[0], noise[1] };
            const double own = std::log2 (bandHz[(size_t) b]);
            const double below = b > 0 ? std::log2 (bandHz[(size_t) b - 1]) : own - 1.0, above = b < bands - 1 ? std::log2 (bandHz[(size_t) b + 1]) : own + 1.0;

            for (int i = 0; i <= size / 2; ++i)
            {
                const double o = std::log2 (std::max (1.0e-3, i * rate / size));
                double w = o <= own ? (b == 0 ? 1.0 : (o - below) / (own - below)) : (b == bands - 1 ? 1.0 : (above - o) / (above - own));
                w = std::sin (pi / 2.0 * std::clamp (w, 0.0, 1.0));     // powers of neighbours add up to 1

                for (auto& c : band)
                {
                    c[(size_t) i] *= w;
                    if (i > 0 && i < size / 2)
                        c[(size_t) (size - i)] *= w;
                }
            }

            for (auto& c : band)
                fft.runBack (c.data());

            // both sides at equal power, then mixed to the correlation of the band
            const double k = std::clamp (t.headLink[(size_t) b], -0.95, 0.95), r = std::sqrt (1.0 - k * k);
            std::array<std::vector<double>, 2> side;

            for (int s = 0; s < 2; ++s)
            {
                side[(size_t) s].resize ((size_t) length);
                for (int i = 0; i < length; ++i)
                {
                    const double l = band[0][(size_t) (i + lead)].real(), q = band[1][(size_t) (i + lead)].real();
                    side[(size_t) s][(size_t) i] = s == 0 ? l : k * l + r * q;
                }
            }

            // The envelope holds for the power in each step: level the noise
            // per step first, with gains that move from middle to middle.
            std::array<double, headSteps + 2> at {};
            std::array<std::array<double, headSteps + 2>, 2> gain {};

            for (int s = 0; s < 2; ++s)
                for (int j = 0; j < headSteps; ++j)
                {
                    const int from = (int) (t.headMs[(size_t) j] / 1000.0 * rate), to = std::min (length, (int) (t.headMs[(size_t) j + 1] / 1000.0 * rate));
                    double e = 0.0;
                    for (int i = from; i < to; ++i)
                        e += side[(size_t) s][(size_t) i] * side[(size_t) s][(size_t) i];

                    const double width = bandHz[(size_t) b] * 0.35 * (above - below);
                    const double want = std::pow (10.0, t.head[(size_t) b][(size_t) j] / 10.0) * width * 2.0 / 44100.0 * (44100.0 / rate) * (44100.0 / rate);
                    gain[(size_t) s][(size_t) j + 1] = std::sqrt (want / (e / std::max (1, to - from) + 1.0e-30));
                    at[(size_t) j + 1] = 0.5 * (from + to);
                }

            for (int s = 0; s < 2; ++s)
            {
                auto& g = gain[(size_t) s];
                g[0] = g[1];
                g[headSteps + 1] = 0.0;
                at[headSteps + 1] = length;
                auto& sum = s == 0 ? sum0 : sum1;

                for (int i = 0, j = 0; i < length; ++i)
                {
                    while (j < headSteps && i >= at[(size_t) j + 1])
                        ++j;

                    const double p = (i - at[(size_t) j]) / std::max (1.0, at[(size_t) j + 1] - at[(size_t) j]);
                    sum[(size_t) i] += side[(size_t) s][(size_t) i] * (g[(size_t) j] + (g[(size_t) j + 1] - g[(size_t) j]) * std::clamp (p, 0.0, 1.0));
                }
            }
        }

        for (int i = 0; i < length; ++i)
        {
            out[0][(size_t) i] = (float) sum0[(size_t) i];
            out[1][(size_t) i] = (float) sum1[(size_t) i];
        }

        return out;
    }

    // Convolution of one input with the two sides of the head, without
    // latency: the first block directly, the rest in blocks of equal size
    class Head
    {
    public:
        void prepare (double rate)
        {
            block = 128;
            while (block < rate / 480.0)
                block *= 2;

            const auto head = makeHead (rate);
            fft.prepare (block * 2);
            parts = std::max (1, ((int) head[0].size() + block - 1) / block - 1);

            for (size_t s = 0; s < 2; ++s)
            {
                start[s].assign ((size_t) block, 0.0f);
                for (int i = 0; i < std::min (block, (int) head[s].size()); ++i)
                    start[s][(size_t) (block - 1 - i)] = head[s][(size_t) i];

                spectra[s].assign ((size_t) (parts * (block + 1)), {});
                std::vector<std::complex<float>> x ((size_t) block * 2);

                for (int p = 0; p < parts; ++p)
                {
                    std::fill (x.begin(), x.end(), std::complex<float>());
                    for (int i = 0; i < block; ++i)
                        if ((p + 1) * block + i < (int) head[s].size())
                            x[(size_t) i] = head[s][(size_t) ((p + 1) * block + i)];
                    fft.run (x.data());
                    for (int i = 0; i <= block; ++i)
                        spectra[s][(size_t) (p * (block + 1) + i)] = x[(size_t) i] * (1.0f / (float) (block * 2));
                }
            }

            work.resize ((size_t) block * 2);
            sum.resize ((size_t) block + 1);
            past.resize ((size_t) (parts * (block + 1)));
            input.resize ((size_t) block * 2);
            rest[0].resize ((size_t) block);
            rest[1].resize ((size_t) block);
            reset();
        }

        void reset()
        {
            std::fill (past.begin(), past.end(), std::complex<float>());
            std::fill (input.begin(), input.end(), 0.0f);
            for (auto& r : rest)
                std::fill (r.begin(), r.end(), 0.0f);
            at = 0;
            newest = 0;
        }

        void process (float x, double& left, double& right)
        {
            input[(size_t) (block + at)] = x;
            const float* from = input.data() + at + 1;
            float l = 0.0f, r = 0.0f;
            const float *a = start[0].data(), *b = start[1].data();

            for (int i = 0; i < block; i += 8)      // eight sums side by side, so the compiler can use wide registers
            {
                float pl[8], pr[8];
                for (int k = 0; k < 8; ++k)
                {
                    pl[k] = from[i + k] * a[i + k];
                    pr[k] = from[i + k] * b[i + k];
                }
                for (int k = 0; k < 8; ++k)
                {
                    l += pl[k];
                    r += pr[k];
                }
            }

            left = l + rest[0][(size_t) at];
            right = r + rest[1][(size_t) at];

            if (++at == block)
                nextBlock();
        }

    private:
        Fft<float> fft;
        int block = 128, parts = 1, at = 0, newest = 0;
        std::array<std::vector<float>, 2> start, rest;
        std::array<std::vector<std::complex<float>>, 2> spectra;
        std::vector<std::complex<float>> past, work, sum;
        std::vector<float> input;

        // The two halves of `input` hold the last and the current block
        void nextBlock()
        {
            at = 0;
            newest = (newest + parts - 1) % parts;

            for (int i = 0; i < block * 2; ++i)
                work[(size_t) i] = input[(size_t) i];
            fft.run (work.data());
            std::copy (work.begin(), work.begin() + block + 1, past.begin() + newest * (block + 1));
            std::copy (input.begin() + block, input.end(), input.begin());

            // both sides in one transform: left + i * right
            std::fill (work.begin(), work.end(), std::complex<float>());

            for (size_t s = 0; s < 2; ++s)
            {
                std::fill (sum.begin(), sum.end(), std::complex<float>());

                for (int p = 0; p < parts; ++p)
                {
                    const auto* x = past.data() + ((newest + p) % parts) * (block + 1);
                    const auto* h = spectra[s].data() + p * (block + 1);
                    for (int i = 0; i <= block; ++i)
                        sum[(size_t) i] += std::complex<float> (x[i].real() * h[i].real() - x[i].imag() * h[i].imag(), x[i].real() * h[i].imag() + x[i].imag() * h[i].real());
                }

                const std::complex<float> turn = s == 0 ? std::complex<float> (1.0f, 0.0f) : std::complex<float> (0.0f, 1.0f);
                for (int i = 0; i <= block; ++i)
                    work[(size_t) i] += turn * sum[(size_t) i];
                for (int i = 1; i < block; ++i)
                    work[(size_t) (block * 2 - i)] += turn * std::conj (sum[(size_t) i]);
            }

            fft.runBack (work.data());

            for (int i = 0; i < block; ++i)
            {
                rest[0][(size_t) i] = work[(size_t) (block + i)].real();
                rest[1][(size_t) i] = work[(size_t) (block + i)].imag();
            }
        }
    };

    class Tail
    {
    public:
        void prepare (double sampleRate)
        {
            rate = sampleRate;
            const auto& t = tuning();
            Random random ((uint64_t) t.tailSeed);

            // lengths spread evenly on a log scale, each a little off its place
            double longest = 0.0;
            for (int l = 0; l < lines; ++l)
            {
                const double place = (l + 0.8 * (random.uniform() - 0.5)) / (lines - 1.0);
                length[(size_t) l] = t.lineMs[0] * std::pow (t.lineMs[1] / t.lineMs[0], std::clamp (place, 0.0, 1.0)) / 1000.0 * rate;
                longest = std::max (longest, length[(size_t) l]);
                phase[(size_t) l] = startPhase[(size_t) l] = random.uniform();
                speed[(size_t) l] = t.driftHz * (0.7 + 0.6 * random.uniform()) / rate;
            }

            int size = 1;
            while (size < longest + t.driftMs / 1000.0 * rate + 8)
                size *= 2;
            mask = size - 1;
            memory.assign ((size_t) (size * lines), 0.0f);

            int before = 1;
            while (before < (t.tailDelayMs + t.tapsMs) / 1000.0 * rate + 4)
                before *= 2;
            inputMask = before - 1;
            input.assign ((size_t) before, 0.0f);

            for (int l = 0; l < lines; ++l)
                for (int k = 0; k < taps; ++k)
                {
                    tapAt[(size_t) l][(size_t) k] = (int) ((t.tailDelayMs + t.tapsMs * (k + random.uniform()) / taps) / 1000.0 * rate);
                    tapGain[(size_t) l][(size_t) k] = (float) ((random.next() & 1 ? 1.0 : -1.0) / std::sqrt ((double) taps));
                }

            // each line to both sides; the two rows are orthogonal, so the
            // sides are uncorrelated
            for (int l = 0; l < lines; ++l)
            {
                const double turn = 2.0 * pi * (l + 0.5) / lines * 3.0;
                toLeft[(size_t) l] = std::cos (turn) * std::sqrt (2.0 / lines);
                toRight[(size_t) l] = std::sin (turn) * std::sqrt (2.0 / lines);
            }

            for (int s = 0; s < betweenSteps + 2; ++s)
                for (int k = 0; k < betweenTaps; ++k)
                {
                    const double x = k - (betweenTaps / 2 - 1) - (double) s / betweenSteps, w = bessel (8.0 * std::sqrt (std::max (0.0, 1.0 - x * x * 4.0 / (betweenTaps * betweenTaps)))) / bessel (8.0);
                    between[(size_t) s][(size_t) k] = (float) ((std::abs (x) < 1.0e-9 ? 1.0 : std::sin (pi * x) / (pi * x)) * w);
                }

            for (auto& row : between)      // no gain at any frequency, whatever the place: an endless tail would grow
            {
                double most = 0.0;
                for (int i = 0; i < 64; ++i)
                {
                    std::complex<double> sum;
                    for (int k = 0; k < betweenTaps; ++k)
                        sum += (double) row[(size_t) k] * std::polar (1.0, pi * i / 64.0 * k);
                    most = std::max (most, std::abs (sum));
                }
                for (float& c : row)
                    c /= (float) (most * 1.00001);
            }

            loss.prepare (rate);
            for (auto& pass : tone)
                pass.prepare (rate);
            std::array<std::array<double, 1>, bands> g;
            for (size_t b = 0; b < bands; ++b)
                g[b][0] = std::pow (10.0, t.tone[b] / 40.0);    // half of it in each of two passes: steep enough for the top end
            for (auto& pass : tone)
                pass.set (g, 0);
            fresh = true;
            reset();
        }

        void reset()
        {
            std::fill (memory.begin(), memory.end(), 0.0f);
            std::fill (input.begin(), input.end(), 0.0f);
            loss.reset();
            for (auto& pass : tone)
                pass.reset();
            phase = startPhase;
            write = inputWrite = 0;
            depth = depthAim;
            fresh = true;
        }

        void set (double knob, bool drift)
        {
            if (! fresh && knob == lastKnob && drift == lastDrift)
                return;

            const auto& t = tuning();
            const double place = std::clamp (knob, 0.0, 1.0);
            size_t j = 0;
            while (j + 2 < fadeSteps && place > t.fadeAt[j + 1])
                ++j;
            const double p = (place - t.fadeAt[j]) / (t.fadeAt[j + 1] - t.fadeAt[j]);
            size_t d = 0;
            while (d + 2 < t.driftAt.size() && place > t.driftAt[d + 1])
                ++d;
            const double share = t.driftShare[d] + (t.driftShare[d + 1] - t.driftShare[d]) * (place - t.driftAt[d]) / (t.driftAt[d + 1] - t.driftAt[d]);
            std::array<std::array<double, lines>, bands> g;

            for (size_t b = 0; b < bands; ++b)
            {
                // rows hold fades per second (1 / seconds to -60 dB)
                double perSecond = t.fade[j][b] > 0.0 && t.fade[j + 1][b] > 0.0 ? t.fade[j][b] * std::pow (t.fade[j + 1][b] / t.fade[j][b], p)
                                                                              : t.fade[j][b] + (t.fade[j + 1][b] - t.fade[j][b]) * p;
                if (drift)
                    perSecond += share * t.driftLoss[b];
                perSecond = std::max (0.0, perSecond);

                for (size_t l = 0; l < lines; ++l)
                    g[b][l] = std::pow (10.0, -3.0 * perSecond * length[l] / rate);
            }

            loss.set (g, fresh ? 0 : (int) (0.05 * rate));
            depthAim = drift ? t.driftMs / 1000.0 * rate : 0.0;
            if (fresh)
                depth = depthAim;
            lastKnob = knob;
            lastDrift = drift;
            fresh = false;
        }

        void process (double x, double& left, double& right)
        {
            std::array<double, 1> in { x };
            for (auto& pass : tone)
                pass.process (in);
            input[(size_t) inputWrite] = (float) in[0];
            std::array<double, lines> v;
            depth += (depthAim - depth) * driftGlide / rate;
            const bool moving = depth > 1.0e-3;

            for (size_t l = 0; l < lines; ++l)
            {
                const float* m = memory.data() + l * (size_t) (mask + 1);
                double back = length[l];

                if (moving)
                {
                    phase[l] += speed[l];
                    if (phase[l] >= 1.0)
                        phase[l] -= 1.0;
                    back += depth * (4.0 * std::abs (phase[l] - 0.5) - 1.0) * 0.5;     // triangle: a steady shift in pitch, up and down
                    const int whole = (int) back;
                    const double f = back - whole;
                    const double row = f * betweenSteps;
                    const auto& low = between[(size_t) row];
                    const auto& high = between[(size_t) row + 1];
                    const float p = (float) (row - (int) row);
                    float sum = 0.0f;
                    for (int k = 0; k < betweenTaps; ++k)
                        sum += m[(write - whole + betweenTaps / 2 - 1 - k) & mask] * (low[(size_t) k] + p * (high[(size_t) k] - low[(size_t) k]));
                    v[l] = sum;
                }
                else
                    v[l] = m[(write - (int) back) & mask];
            }

            double l = 0.0, r = 0.0;
            for (size_t i = 0; i < lines; ++i)
            {
                l += v[i] * toLeft[i];
                r += v[i] * toRight[i];
            }
            left = l;
            right = r;
            loss.process (v);

            // Hadamard matrix: every line into every line, no energy lost
            for (size_t half = 1; half < lines; half *= 2)
                for (size_t i = 0; i < lines; i += half * 2)
                    for (size_t k = i; k < i + half; ++k)
                    {
                        const double a = v[k], b = v[k + half];
                        v[k] = a + b;
                        v[k + half] = a - b;
                    }

            for (size_t i = 0; i < lines; ++i)
            {
                float s = 0.0f;
                for (size_t k = 0; k < taps; ++k)
                    s += input[(size_t) ((inputWrite - tapAt[i][k]) & inputMask)] * tapGain[i][k];
                memory[i * (size_t) (mask + 1) + (size_t) write] = (float) (v[i] * 0.25) + s + 1.0e-20f;
            }

            write = (write + 1) & mask;
            inputWrite = (inputWrite + 1) & inputMask;
        }

    private:
        static constexpr int taps = 16;
        static constexpr int betweenTaps = 12, betweenSteps = 64;   // reading between two samples: sinc with a Kaiser window, flat to 0.002 dB up to 12 kHz

        static double bessel (double x)     // I0, for the window
        {
            double sum = 1.0, term = 1.0;
            for (int k = 1; k < 30; ++k)
                sum += term *= x * x / (4.0 * k * k);
            return sum;
        }

        static constexpr double driftGlide = 20.0;   // per second: Drift on and off without a click

        std::array<std::array<float, betweenTaps>, betweenSteps + 2> between {};

        double rate = 44100.0;
        std::array<double, lines> length {}, phase {}, startPhase {}, speed {}, toLeft {}, toRight {};
        std::array<std::array<int, taps>, lines> tapAt {};
        std::array<std::array<float, taps>, lines> tapGain {};
        std::vector<float> memory, input;
        int mask = 0, inputMask = 0, write = 0, inputWrite = 0;
        ShelfChain<lines> loss;
        std::array<ShelfChain<1>, 2> tone;
        double depth = 0.0, depthAim = 0.0, lastKnob = -1.0;
        bool lastDrift = false, fresh = true;
    };

    class Processor
    {
    public:
        void prepare (double sampleRate, int numChannels)
        {
            rate = sampleRate;
            channels = std::clamp (numChannels, 1, 2);
            head.prepare (rate);
            tail.prepare (rate);
            lowCoef = HighPass::tuned (tuning().lowHz, rate);
            reset();
        }

        void reset()
        {
            head.reset();
            tail.reset();
            bassCut = low = {};
            fresh = true;
        }

        void setSettings (const Settings& s)
        {
            tail.set (s.fade, s.drift);
            const double blend = std::clamp (s.blend, 0.0, 1.0);
            dryAim = std::sqrt (1.0 - blend * blend);
            // the reverb comes in a little later than the number says
            wetAim = blend * (1.0 - 0.2 * std::pow (1.0 - blend, 4.0));
            cutAim = HighPass::tuned (s.bassCutHz, rate);

            if (fresh)
            {
                dry = dryAim;
                wet = wetAim;
                cut = cutAim;
                fresh = false;
            }
        }

        void process (float* const* data, int numChannels, int n)
        {
            const double glide = 1.0 - std::exp (-1.0 / (0.01 * rate));
            float* l = data[0];
            float* r = numChannels > 1 ? data[1] : nullptr;

            for (int i = 0; i < n; ++i)
            {
                dry += (dryAim - dry) * glide;
                wet += (wetAim - wet) * glide;
                cut += (cutAim - cut) * glide;

                const double x = low.process (bassCut.process (r != nullptr ? 0.5 * (l[i] + r[i]) : l[i], cut), lowCoef);
                double hl, hr, tl, tr;
                head.process ((float) x, hl, hr);
                tail.process (x, tl, tr);

                if (r != nullptr)
                {
                    l[i] = (float) (dry * l[i] + wet * (hl + tl));
                    r[i] = (float) (dry * r[i] + wet * (hr + tr));
                }
                else
                    l[i] = (float) (dry * l[i] + wet * (hl + tl));
            }
        }

    private:
        double rate = 44100.0;
        int channels = 2;
        Head head;
        Tail tail;
        HighPass bassCut, low;      // the knob and the fixed lower end of the plate
        double lowCoef = 0.0;
        double dry = 0.0, wet = 1.0, cut = 0.0, dryAim = 0.0, wetAim = 1.0, cutAim = 0.0;
        bool fresh = true;
    };
}
