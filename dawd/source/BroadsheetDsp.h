#pragma once

// Plate reverb without engine or JUCE dependencies, for the built-in
// "Broadsheet": five metal sheets behind a clean, a transistor or a valve stage.
//
// Left and right are two sheets of their own. Each side goes through the
// stage, Bass Cut, Treble Cut and two bells and, after Gap, feeds two parts:
//
//  - The head: the first 200 ms, the same for every Fade. A metal sheet
//    answers at once and densely, the treble first, the bass some 20 ms
//    later. The head is noise from a fixed seed, shaped per band with the
//    envelope in Tuning and convolved with the input in blocks (the first
//    block directly, so there is no latency).
//  - The tail: 16 delay lines per side with a lossless feedback matrix, fed
//    after the first 100 ms through short random taps per line. A chain of
//    gentle shelves per line sets how fast each band fades.
//
// The fade time per band is a table over the Fade knob: up to about five
// seconds a damper shapes it, above that the whole curve grows with the knob,
// at the end only the treble still fades. Drift moves the delay lines. Duck
// takes extra level out of the tail while the input is loud.

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include "BroadsheetTuning.h"
#include "FilterCore.h"

namespace dawd::broadsheet
{
    constexpr double pi = 3.14159265358979323846;
    constexpr int lines = 16;                                  // per side
    constexpr double shortestFade = 0.5, longestFade = 64.0;   // seconds on the knob; the upper end is endless

    using Bands = std::array<double, bands>;

    // Middle of the bands of `fade`; octaves, closer together at the top
    constexpr Bands bandHz { 31.5, 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 11500.0, 15500.0, 19500.0 };

    // ... and of `head` and `tone`: some sheets have steep edges in the treble
    constexpr std::array<double, tones> toneHz { 31.5, 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 5600.0, 7300.0, 8600.0, 10000.0, 11500.0, 13500.0, 15500.0, 17500.0, 19500.0 };

    inline Tuning& tuning() { static Tuning t; return t; }

    enum class Stage { clean, transistor, valve };

    struct Bell
    {
        double gainDb = 0.0, hz = 1000.0, q = 0.7;
        bool operator== (const Bell&) const = default;
    };

    struct Settings
    {
        int sheet = 0;
        Stage stage = Stage::clean;
        double fade = 0.37;                  // 0..1 along the knob, 1 = endless
        double gapMs = 0.0;
        double drift = 0.0, driftHz = 1.0;   // drift 0..1
        double bassCutHz = 20.0, trebleCutHz = 20000.0;
        int bassPoles = 4, treblePoles = 2;  // 1, 2 or 4
        std::array<Bell, 2> bells {};
        double duckAtDb = 0.0;               // 0 = off
        double duckFade = 0.0;               // place on the Fade knob
        double duckReturnMs = 125.0;
        double spread = 1.0;                 // 0..1
        double turn = 0.0;                   // degrees, -45..45
        double pushDb = 0.0, levelDb = 0.0;
        double blend = 1.0;                  // 0..1
    };

    inline double fadeSeconds (double knob)   { return shortestFade * std::pow (longestFade / shortestFade, knob); }
    inline double fadeKnob (double seconds)   { return std::log (seconds / shortestFade) / std::log (longestFade / shortestFade); }
    inline double dbToGain (double db)        { return std::pow (10.0, db / 20.0); }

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
                twiddles[(size_t) i] = std::complex<T> ((T) std::cos (2.0 * pi * i / n), (T) -std::sin (2.0 * pi * i / n));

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

    private:
        int size = 0;
        std::vector<std::complex<T>> twiddles;
        std::vector<int> order;
    };

    // ------------------------------------------------------------------ head

    // Both sides of the head of a sheet: noise with the envelope of Tuning
    inline std::array<std::vector<float>, 2> makeHead (int sheet, double rate)
    {
        const auto& t = tuning();
        const int length = (int) std::ceil (t.headMs.back() / 1000.0 * rate);
        int size = 1;
        while (size < length * 5 / 4)
            size *= 2;

        Fft<double> fft;
        fft.prepare (size);
        Random random ((uint64_t) (t.headSeed + sheet));
        std::vector<std::complex<double>> noise ((size_t) size), band ((size_t) size);

        // left as the real and right as the imaginary part: the band filters are real, so the sides stay apart
        for (auto& n : noise)
        {
            const double l = random.normal();
            n = { l, random.normal() };
        }

        fft.run (noise.data());
        const int lead = (size - length) / 2;    // a margin, so the ends do not touch
        std::array<std::vector<float>, 2> head { std::vector<float> ((size_t) length, 0.0f), std::vector<float> ((size_t) length, 0.0f) };

        for (int b = 0; b < tones; ++b)
        {
            const double own = std::log2 (toneHz[(size_t) b]);
            const double below = b > 0 ? std::log2 (toneHz[(size_t) b - 1]) : own - 1.0, above = b < tones - 1 ? std::log2 (toneHz[(size_t) b + 1]) : own + 1.0;

            for (int i = 0; i <= size / 2; ++i)
            {
                const double o = std::log2 (std::max (1.0e-3, i * rate / size));
                double w = o <= own ? (o - below) / (own - below) : (b == tones - 1 ? 1.0 - (o - own) * 4.0 : (above - o) / (above - own));
                if ((o <= own ? own : above) > std::log2 (8000.0) && ! (b == tones - 1 && o > own))
                    w = 2.0 * w - 0.5;                                  // close bands with steep edges: less of the neighbours
                w = std::sin (pi / 2.0 * std::clamp (w, 0.0, 1.0));     // powers of neighbours add up to 1
                band[(size_t) i] = noise[(size_t) i] * w;
                if (i > 0 && i < size / 2)
                    band[(size_t) (size - i)] = noise[(size_t) (size - i)] * w;
            }

            fft.runBack (band.data());
            const double* samples = reinterpret_cast<const double*> (band.data() + lead);
            const double width = toneHz[(size_t) b] * 0.35 * (above - below);

            for (size_t side = 0; side < 2; ++side)
            {
                // The envelope holds for the power in each step: level the noise
                // per step first, with gains that move from middle to middle.
                std::array<double, headSteps + 2> at {}, gain {};

                for (size_t j = 0; j < headSteps; ++j)
                {
                    const int from = (int) (t.headMs[j] / 1000.0 * rate), to = std::min (length, (int) (t.headMs[j + 1] / 1000.0 * rate));
                    // low bands move slowly: level those over a longer stretch
                    const int more = std::clamp ((int) (0.5 * rate / width) - (to - from) / 2, 0, lead);
                    double e = 0.0;
                    for (int i = from - more; i < to + more; ++i)
                        e += samples[i * 2 + (int) side] * samples[i * 2 + (int) side];

                    const double want = std::pow (10.0, t.head[(size_t) sheet][side][(size_t) b][j] / 10.0) * width * 2.0 * 44100.0 / (rate * rate);
                    gain[j + 1] = std::sqrt (want / (e / std::max (1, to - from + 2 * more) + 1.0e-30));
                    at[j + 1] = 0.5 * (from + to);
                }

                gain[0] = gain[1];
                at[headSteps + 1] = length;
                std::vector<double> g ((size_t) length);

                for (size_t i = 0, j = 0; i < (size_t) length; ++i)
                {
                    while (j < headSteps && (double) i >= at[j + 1])
                        ++j;

                    const double p = ((double) i - at[j]) / std::max (1.0, at[j + 1] - at[j]);
                    g[i] = gain[j] + (gain[j + 1] - gain[j]) * std::clamp (p, 0.0, 1.0);
                }

                // A band cannot change faster than it is wide: smooth the
                // envelope forth and back, else a low band spills into its neighbours
                const double keep = std::exp (-pi * width / rate);
                for (int pass = 0; pass < 2; ++pass)
                {
                    double y = pass == 0 ? g.front() : g.back();
                    for (size_t k = 0; k < (size_t) length; ++k)
                    {
                        auto& v = g[pass == 0 ? k : (size_t) length - 1 - k];
                        v = y = v + keep * (y - v);
                    }
                }

                for (size_t i = 0; i < (size_t) length; ++i)
                    head[side][i] += (float) (samples[(std::ptrdiff_t) (i * 2 + side)] * g[i]);
            }
        }

        return head;
    }

    // The tone of the tail as a filter of linear phase; its delay is part of the
    // time until the tail starts
    inline int toneHalf (double rate)   { return (int) std::ceil (0.0464 * rate); }

    inline std::vector<float> makeTone (int sheet, size_t side, double rate)
    {
        const auto& gains = tuning().tone[(size_t) sheet][side];
        const int half = toneHalf (rate);
        int size = 1;
        while (size < half * 4)
            size *= 2;

        Fft<double> fft;
        fft.prepare (size);
        std::vector<std::complex<double>> x ((size_t) size);
        size_t b = 0;

        for (int i = 0; i <= size / 2; ++i)
        {
            const double hz = std::max (toneHz[0], i * rate / size);
            while (b + 2 < tones && hz > toneHz[b + 1])
                ++b;
            const double p = std::log (hz / toneHz[b]) / std::log (toneHz[b + 1] / toneHz[b]);
            const double db = std::max (-140.0, std::min (gains[b] + (gains[b + 1] - gains[b]) * p, p > 1.0 ? gains[b + 1] : 100.0));
            x[(size_t) i] = x[(size_t) ((size - i) % size)] = dbToGain (db) / size;
        }

        fft.run (x.data());
        std::vector<float> tone ((size_t) half * 2 + 1);

        for (int i = -half; i <= half; ++i)
            tone[(size_t) (i + half)] = (float) (x[(size_t) ((i + size) % size)].real() * (0.5 + 0.5 * std::cos (pi * i / (half + 1.0))));

        return tone;
    }

    // Complex numbers, real and imaginary parts apart: the compiler can use wide registers
    struct Split
    {
        std::vector<float> re, im;

        void assign (size_t n)   { re.assign (n, 0.0f); im.assign (n, 0.0f); }
        void clear()             { assign (re.size()); }
    };

    // The heads of all sheets at one sample rate, ready for the convolution
    struct Heads
    {
        int block = 128, parts = 1, toneParts = 1;
        std::array<std::array<std::vector<float>, 2>, sheets> start;                    // the first block, backwards
        std::array<std::array<Split, 2>, sheets> spectra;                               // the other blocks
        std::array<std::array<Split, 2>, sheets> tone;                                  // the tone of the tail

        explicit Heads (double rate)
        {
            while (block < rate / 480.0)
                block *= 2;

            Fft<float> fft;
            fft.prepare (block * 2);

            for (int s = 0; s < sheets; ++s)
            {
                const auto both = makeHead (s, rate);

                for (int side = 0; side < 2; ++side)
                {
                    const auto& head = both[(size_t) side];
                    const int length = (int) head.size();
                    parts = std::max (1, (length + block - 1) / block - 1);
                    auto& first = start[(size_t) s][(size_t) side];
                    first.assign ((size_t) block, 0.0f);

                    for (int i = 0; i < std::min (block, length); ++i)
                        first[(size_t) (block - 1 - i)] = head[(size_t) i];

                    spectra[(size_t) s][(size_t) side] = split (fft, head, block, parts);

                    const auto shape = makeTone (s, (size_t) side, rate);
                    toneParts = ((int) shape.size() + block - 1) / block;
                    tone[(size_t) s][(size_t) side] = split (fft, shape, 0, toneParts);
                }
            }
        }

        // Samples until the tone of the tail has passed: one block and half the filter
        static int toneDelay (double rate)
        {
            int size = 128;
            while (size < rate / 480.0)
                size *= 2;
            return size + toneHalf (rate);
        }

        // The spectra of blocks of a filter, the first one at `from`
        Split split (const Fft<float>& fft, const std::vector<float>& filter, int from, int count) const
        {
            Split out;
            out.assign ((size_t) (count * (block + 1)));
            std::vector<std::complex<float>> x ((size_t) block * 2);

            for (int p = 0; p < count; ++p)
            {
                std::fill (x.begin(), x.end(), std::complex<float>());
                for (int i = 0; i < block; ++i)
                    if (from + p * block + i < (int) filter.size())
                        x[(size_t) i] = filter[(size_t) (from + p * block + i)];
                fft.run (x.data());
                for (int i = 0; i <= block; ++i)
                {
                    out.re[(size_t) (p * (block + 1) + i)] = x[(size_t) i].real() / (float) (block * 2);
                    out.im[(size_t) (p * (block + 1) + i)] = x[(size_t) i].imag() / (float) (block * 2);
                }
            }

            return out;
        }

        // Made once per sample rate and shared by all instances
        static std::shared_ptr<const Heads> get (double rate)
        {
            static std::mutex lock;
            static std::map<double, std::weak_ptr<const Heads>> made;
            const std::lock_guard<std::mutex> guard (lock);
            auto heads = made[rate].lock();

            if (heads == nullptr)
                made[rate] = heads = std::make_shared<const Heads> (rate);

            return heads;
        }
    };

    // Convolution of both sides with their heads, without latency: the first
    // block directly, the rest in blocks of equal size. The same spectra of the
    // input give the input of the tail in its tone, `Heads::toneDelay` later.
    class Head
    {
    public:
        void prepare (double rate)
        {
            heads = Heads::get (rate);
            block = heads->block;
            fft.prepare (block * 2);
            work.assign ((size_t) block * 2, {});

            for (size_t s = 0; s < 2; ++s)
            {
                past[s].assign ((size_t) (heads->parts * (block + 1)));
                sum[s].assign ((size_t) block + 1);
                input[s].assign ((size_t) block * 2, 0.0f);
                rest[s].assign ((size_t) block, 0.0f);
                toned[s].assign ((size_t) block, 0.0f);
            }

            at = newest = 0;
        }

        void reset()
        {
            for (size_t s = 0; s < 2; ++s)
            {
                past[s].clear();
                std::fill (input[s].begin(), input[s].end(), 0.0f);
                std::fill (rest[s].begin(), rest[s].end(), 0.0f);
                std::fill (toned[s].begin(), toned[s].end(), 0.0f);
            }

            at = newest = 0;
        }

        void process (int sheet, const std::array<double, 2>& x, std::array<double, 2>& out, std::array<double, 2>& toTail)
        {
            for (size_t s = 0; s < 2; ++s)
            {
                input[s][(size_t) (block + at)] = (float) x[s];
                const float* from = input[s].data() + at + 1;
                const float* with = heads->start[(size_t) sheet][s].data();
                std::array<float, 8> part {};             // eight sums side by side, so the compiler can use wide registers

                for (int i = 0; i < block; i += 8)
                    for (int k = 0; k < 8; ++k)
                        part[(size_t) k] += from[i + k] * with[i + k];

                float all = rest[s][(size_t) at];
                for (auto p : part)
                    all += p;
                out[s] = all;
                toTail[s] = toned[s][(size_t) at];
            }

            if (++at == block)
                nextBlock (sheet);
        }

    private:
        std::shared_ptr<const Heads> heads;
        Fft<float> fft;
        int block = 128, at = 0, newest = 0;
        std::array<std::vector<float>, 2> input, rest, toned;         // input: the last and the current block
        std::array<Split, 2> past, sum;
        std::vector<std::complex<float>> work;

        // Both sides in one transform there (left + i * right) and one back
        void nextBlock (int sheet)
        {
            at = 0;
            newest = (newest + heads->parts - 1) % heads->parts;
            const int size = block * 2;

            for (int i = 0; i < size; ++i)
                work[(size_t) i] = { input[0][(size_t) i], input[1][(size_t) i] };

            fft.run (work.data());

            for (int i = 0; i <= block; ++i)
            {
                const auto a = work[(size_t) i], b = std::conj (work[(size_t) ((size - i) % size)]);
                const auto r = (a - b) * 0.5f;
                const auto k = (size_t) (newest * (block + 1) + i);
                past[0].re[k] = (a.real() + b.real()) * 0.5f;
                past[0].im[k] = (a.imag() + b.imag()) * 0.5f;
                past[1].re[k] = r.imag();
                past[1].im[k] = -r.real();
            }

            for (size_t s = 0; s < 2; ++s)
                std::copy (input[s].begin() + block, input[s].end(), input[s].begin());

            convolve (heads->spectra[(size_t) sheet], heads->parts, rest);
            convolve (heads->tone[(size_t) sheet], heads->toneParts, toned);
        }

        void convolve (const std::array<Split, 2>& filters, int parts, std::array<std::vector<float>, 2>& out)
        {
            const int size = block * 2;

            for (size_t s = 0; s < 2; ++s)
            {
                sum[s].clear();
                float* re = sum[s].re.data();
                float* im = sum[s].im.data();

                for (int p = 0; p < parts; ++p)
                {
                    const auto from = (size_t) (((newest + p) % heads->parts) * (block + 1)), with = (size_t) (p * (block + 1));
                    const float *xr = past[s].re.data() + from, *xi = past[s].im.data() + from, *hr = filters[s].re.data() + with, *hi = filters[s].im.data() + with;

                    for (int i = 0; i <= block; ++i)
                    {
                        re[i] += xr[i] * hr[i] - xi[i] * hi[i];
                        im[i] += xr[i] * hi[i] + xi[i] * hr[i];
                    }
                }
            }

            for (int i = 0; i <= block; ++i)
            {
                const float lr = sum[0].re[(size_t) i], li = sum[0].im[(size_t) i], rr = sum[1].re[(size_t) i], ri = sum[1].im[(size_t) i];
                work[(size_t) i] = { lr - ri, li + rr };
                if (i > 0 && i < block)
                    work[(size_t) (size - i)] = { lr + ri, rr - li };
            }

            fft.runBack (work.data());

            for (int i = 0; i < block; ++i)
            {
                out[0][(size_t) i] = work[(size_t) (block + i)].real();
                out[1][(size_t) i] = work[(size_t) (block + i)].imag();
            }
        }
    };

    // ------------------------------------------------------------------ tail

    // Curve over the bands as a gain and a chain of first-order shelves
    // between neighbouring bands; `n` lanes run side by side.
    template <int n>
    class ShelfChain
    {
    public:
        using Grid = std::array<std::array<double, n>, bands>;

        void prepare (double rate)
        {
            for (int b = 0; b < bands - 1; ++b)
            {
                const double hz = std::min (std::sqrt (bandHz[(size_t) b] * bandHz[(size_t) b + 1]), rate * 0.49);
                const double g = std::tan (pi * hz / rate);
                coef[(size_t) b] = g / (1.0 + g);
            }

            reset();
        }

        void reset()   { state = {}; }

        // gains: factor per band and lane; reached after `steps` samples
        void set (const Grid& gains, int steps)
        {
            for (size_t l = 0; l < (size_t) n; ++l)
                for (size_t b = 0; b < bands; ++b)
                {
                    target[b][l] = b == 0 ? gains[0][l] : gains[b][l] / gains[b - 1][l];
                    slope[b][l] = steps > 0 ? (target[b][l] - gain[b][l]) / steps : 0.0;
                }

            left = steps;

            if (steps <= 0)
                gain = target;
        }

        void process (std::array<double, n>& x)
        {
            if (left > 0)
            {
                if (--left == 0)
                    gain = target;
                else
                    for (size_t b = 0; b < bands; ++b)
                        for (size_t l = 0; l < (size_t) n; ++l)
                            gain[b][l] += slope[b][l];
            }

            for (size_t l = 0; l < (size_t) n; ++l)
                x[l] *= gain[0][l];

            for (size_t b = 0; b < bands - 1; ++b)
            {
                auto& s = state[b];
                auto& g = gain[b + 1];
                const double c = coef[b];

                for (size_t l = 0; l < (size_t) n; ++l)
                {
                    const double v = (x[l] - s[l]) * c, low = v + s[l];
                    s[l] = low + v;
                    x[l] = low + g[l] * (x[l] - low);
                }
            }
        }

    private:
        std::array<double, bands> coef {};
        Grid state {}, gain {}, target {}, slope {};
        int left = 0;
    };

    // Extra fall in dB per second while Duck pulls the knob to `knob`
    inline double duckLoss (double knob)
    {
        const auto& t = tuning();
        constexpr double last = 0.4;                // a longer target does not duck

        if (knob >= last)
            return t.duck.back() * fadeSeconds (last) / fadeSeconds (knob);

        const double place = std::max (0.0, knob) / last * (double) (t.duck.size() - 1);
        const size_t i = std::min ((size_t) place, t.duck.size() - 2);
        return t.duck[i] + (t.duck[i + 1] - t.duck[i]) * (place - (double) i);
    }

    class Tail
    {
    public:
        static constexpr int all = lines * 2;

        void prepare (double sampleRate)
        {
            rate = sampleRate;
            const auto& t = tuning();
            Random random ((uint64_t) t.tailSeed);

            // lengths spread evenly on a log scale, each a little off its place
            double longest = 0.0;
            for (size_t l = 0; l < all; ++l)
            {
                const double place = ((double) (l % lines) + 0.8 * (random.uniform() - 0.5)) / (lines - 1.0);
                length[l] = std::round (t.lineMs[0] * std::pow (t.lineMs[1] / t.lineMs[0], std::clamp (place, 0.0, 1.0)) / 1000.0 * rate);
                longest = std::max (longest, length[l]);
                startPhase[l] = random.uniform();
                speed[l] = 0.7 + 0.6 * random.uniform();
                toOut[l] = (random.next() & 1 ? 1.0 : -1.0) / std::sqrt ((double) lines);
            }

            int size = 1;
            while (size < longest + 2.0 * longestSwingMs / 1000.0 * rate + 16)
                size *= 2;
            mask = size - 1;
            memory.assign ((size_t) (size * all), 0.0f);

            int before = 1;
            while (before < (t.tailDelayMs + t.tapsMs) / 1000.0 * rate + 4)
                before *= 2;
            inputMask = before - 1;
            const double late = t.tailDelayMs / 1000.0 * rate - Heads::toneDelay (rate);

            for (auto& i : input)
                i.assign ((size_t) before, 0.0f);

            for (size_t l = 0; l < all; ++l)
                for (size_t k = 0; k < taps; ++k)
                {
                    tapAt[l][k] = (int) (late + t.tapsMs * ((double) k + random.uniform()) / taps / 1000.0 * rate);
                    tapGain[l][k] = (float) ((random.next() & 1 ? 1.0 : -1.0) / std::sqrt ((double) taps));
                }

            for (int s = 0; s < betweenSteps + 2; ++s)
                for (int k = 0; k < betweenTaps; ++k)
                {
                    const double x = k - (betweenTaps / 2 - 1) - (double) s / betweenSteps, w = std::cos (pi * x / (betweenTaps + 1.0));
                    between[(size_t) s][(size_t) k] = (float) ((std::abs (x) < 1.0e-9 ? 1.0 : std::sin (pi * x) / (pi * x)) * w * w);
                }

            loss.prepare (rate);
            onset.prepare (rate);
            reset();
        }

        void reset()
        {
            std::fill (memory.begin(), memory.end(), 0.0f);
            for (auto& i : input)
                std::fill (i.begin(), i.end(), 0.0f);
            loss.reset();
            onset.reset();
            phase = startPhase;
            write = inputWrite = 0;
            fresh = true;
            duckGain.fill (1.0);
            lastDuck = 0.0;
        }

        void set (int sheet, double knob, double drift, double driftHz)
        {
            // Every line moves by the same share of pitch, so a slow rate swings wide
            const double hz = std::clamp (driftHz, 0.05, 20.0);
            swingAim = std::min (longestSwingMs, tuning().driftPitch * drift / (2.0 * hz) * 1000.0) / 1000.0 * rate;
            turnsPerSample = hz / rate;

            if (fresh)
                swing = swingAim;

            const double moving = std::clamp (drift / 0.125, 0.0, 1.0);

            if (! fresh && sheet == lastSheet && knob == lastKnob && moving == lastMoving)
                return;

            const auto& t = tuning();
            const auto& table = t.fade[(size_t) sheet];
            const double place = std::clamp (knob, 0.0, 1.0);
            size_t j = 0;
            while (j + 2 < fadeSteps && place > t.fadeAt[j + 1])
                ++j;
            const double p = (place - t.fadeAt[j]) / (t.fadeAt[j + 1] - t.fadeAt[j]);
            const double share = std::clamp ((place - 0.37) / 0.63, 0.0, 1.0);   // the damper hides the loss of Drift
            typename ShelfChain<all>::Grid g;
            typename ShelfChain<2>::Grid first;

            for (size_t b = 0; b < bands; ++b)
            {
                // rows hold fades per second (1 / seconds to -60 dB)
                const double a = table[j][b], c = table[j + 1][b];
                const double perSecond = std::max (0.0, (a > 0.0 && c > 0.0 ? a * std::pow (c / a, p) : a + (c - a) * p) + moving * share * t.driftLoss[b]);

                for (size_t l = 0; l < all; ++l)
                    g[b][l] = std::pow (10.0, -3.0 * perSecond * length[l] / rate);

                // the fade counts from a later (or earlier) moment than the lines do
                first[b].fill (std::pow (10.0, 3.0 * perSecond * t.fadeFromMs[(size_t) sheet][b] / 1000.0));
            }

            const int steps = fresh ? 0 : (int) (0.05 * rate);
            loss.set (g, steps);
            onset.set (first, steps);

            lastSheet = sheet;
            lastKnob = knob;
            lastMoving = moving;
            fresh = false;
        }

        // dB per second on top of the fade
        void setDuck (double perSecond)
        {
            if (perSecond == lastDuck)
                return;

            for (size_t l = 0; l < all; ++l)
                duckGain[l] = std::pow (10.0, -perSecond / 20.0 * length[l] / rate);
            lastDuck = perSecond;
        }

        void process (const std::array<double, 2>& x, std::array<double, 2>& out)
        {
            input[0][(size_t) inputWrite] = (float) x[0];
            input[1][(size_t) inputWrite] = (float) x[1];
            std::array<double, all> v;
            swing += (swingAim - swing) * swingGlide / rate;
            const bool moving = swing > 1.0e-3;

            for (size_t l = 0; l < all; ++l)
            {
                const float* m = memory.data() + l * (size_t) (mask + 1);

                if (moving)
                {
                    phase[l] += speed[l] * turnsPerSample;
                    phase[l] -= std::floor (phase[l]);
                    const double back = length[l] + swing * 4.0 * std::abs (phase[l] - 0.5);     // triangle: a steady shift in pitch, up and down
                    const int whole = (int) back;
                    const double row = (back - whole) * betweenSteps;
                    const auto& low = between[(size_t) row];
                    const auto& high = between[(size_t) row + 1];
                    const float p = (float) (row - (int) row);
                    float sum = 0.0f;
                    for (int k = 0; k < betweenTaps; ++k)
                        sum += m[(write - whole + betweenTaps / 2 - 1 - k) & mask] * (low[(size_t) k] + p * (high[(size_t) k] - low[(size_t) k]));
                    v[l] = sum;
                }
                else
                    v[l] = m[(write - (int) length[l]) & mask];
            }

            // heard behind the loss: the first way through a line fades as well
            loss.process (v);

            for (size_t s = 0; s < 2; ++s)
            {
                double sum = 0.0;
                for (size_t l = 0; l < lines; ++l)
                    sum += v[s * lines + l] * toOut[s * lines + l];
                out[s] = sum;
            }

            onset.process (out);

            for (size_t s = 0; s < 2; ++s)
            {
                double* side = v.data() + s * lines;

                // Hadamard matrix: every line into every line, no energy lost
                for (size_t half = 1; half < lines; half *= 2)
                    for (size_t i = 0; i < lines; i += half * 2)
                        for (size_t k = i; k < i + half; ++k)
                        {
                            const double a = side[k], b = side[k + half];
                            side[k] = a + b;
                            side[k + half] = a - b;
                        }

                for (size_t i = 0; i < lines; ++i)
                {
                    const size_t l = s * lines + i;
                    float in = 0.0f;
                    for (size_t k = 0; k < taps; ++k)
                        in += input[s][(size_t) ((inputWrite - tapAt[l][k]) & inputMask)] * tapGain[l][k];
                    memory[l * (size_t) (mask + 1) + (size_t) write] = (float) (side[i] * 0.25 * duckGain[l]) + in + 1.0e-20f;
                }
            }

            write = (write + 1) & mask;
            inputWrite = (inputWrite + 1) & inputMask;
        }

    private:
        static constexpr size_t taps = 8;
        static constexpr int betweenTaps = 12, betweenSteps = 64;       // reading between two samples: windowed sinc
        static constexpr double swingGlide = 20.0;                      // per second: Drift on and off without a click
        static constexpr double longestSwingMs = 30.0;

        std::array<std::array<float, betweenTaps>, betweenSteps + 2> between {};

        double rate = 44100.0;
        std::array<double, all> length {}, phase {}, startPhase {}, speed {}, toOut {}, duckGain {};
        std::array<std::array<int, taps>, all> tapAt {};
        std::array<std::array<float, taps>, all> tapGain {};
        std::vector<float> memory;
        std::array<std::vector<float>, 2> input;
        int mask = 0, inputMask = 0, write = 0, inputWrite = 0;
        ShelfChain<all> loss;
        ShelfChain<2> onset;
        double swing = 0.0, swingAim = 0.0, turnsPerSample = 0.0, lastKnob = -1.0, lastMoving = -1.0, lastDuck = 0.0;
        int lastSheet = -1;
        bool fresh = true;
    };

    // --------------------------------------------------------------- filters

    struct Coefs
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    };

    // Filters that follow their analog model up to the top of the spectrum:
    // poles by impulse invariance, zeros from the magnitude at zero, at the
    // corner and at half the sample rate (public method by M. Vicanek, 2016).
    struct Matched
    {
        double a1, a2, A0, A1, A2, p0, p1, p2;

        Matched (double hz, double q, double rate)
        {
            const double w = 2.0 * pi * hz / rate, d = 1.0 / (2.0 * q), e = std::exp (-d * w);
            a1 = -2.0 * e * (d <= 1.0 ? std::cos (std::sqrt (1.0 - d * d) * w) : std::cosh (std::sqrt (d * d - 1.0) * w));
            a2 = e * e;
            A0 = (1.0 + a1 + a2) * (1.0 + a1 + a2);
            A1 = (1.0 - a1 + a2) * (1.0 - a1 + a2);
            A2 = -4.0 * a2;
            p1 = std::sin (w / 2.0) * std::sin (w / 2.0);
            p0 = 1.0 - p1;
            p2 = 4.0 * p0 * p1;
        }
    };

    inline Coefs lowPass2 (double hz, double rate)
    {
        const Matched m (hz, std::sqrt (0.5), rate);
        const double r = (m.A0 * m.p0 + m.A1 * m.p1 + m.A2 * m.p2) * 0.5;
        const double s0 = 1.0 + m.a1 + m.a2, s1 = std::sqrt (std::max (0.0, (r - m.A0 * m.p0) / m.p1));
        const double b0 = 0.5 * (s0 + s1);
        return { b0, s0 - b0, 0.0, m.a1, m.a2 };
    }

    inline Coefs lowPass1 (double hz, double rate)
    {
        const double w = 2.0 * pi * hz / rate, a = -std::exp (-w), top = (1.0 - a) / std::sqrt (1.0 + pi * pi / (w * w));
        const double b0 = 0.5 * (1.0 + a + top);
        return { b0, 1.0 + a - b0, 0.0, a, 0.0 };
    }

    inline Coefs highPass2 (double hz, double rate)
    {
        const double g = std::tan (pi * hz / rate), k = std::sqrt (2.0), d = 1.0 / (1.0 + k * g + g * g);
        return { d, -2.0 * d, d, 2.0 * (g * g - 1.0) * d, (1.0 - k * g + g * g) * d };
    }

    inline Coefs highPass1 (double hz, double rate)
    {
        const double g = std::tan (pi * hz * 1.07 / rate), d = 1.0 / (1.0 + g);
        return { d, -d, 0.0, (g - 1.0) * d, 0.0 };
    }

    // Bell whose skirts stay as wide as Q says while the peak gets sharper
    // with the gain; a cut is the exact mirror of a boost
    inline Coefs bellOf (const Bell& bell, double rate)
    {
        if (std::abs (bell.gainDb) < 1.0e-6)
            return {};

        const double g = dbToGain (std::abs (bell.gainDb));
        const Matched m (std::min (bell.hz, rate * 0.49), bell.q * g, rate);
        const double r1 = (m.A0 * m.p0 + m.A1 * m.p1 + m.A2 * m.p2) * g * g, r2 = (-m.A0 + m.A1 + 4.0 * (m.p0 - m.p1) * m.A2) * g * g;
        const double B2 = (r1 - r2 * m.p1 - m.A0) / (4.0 * m.p1 * m.p1), B1 = r2 + m.A0 + 4.0 * (m.p1 - m.p0) * B2;
        const double s0 = 1.0 + m.a1 + m.a2, s1 = std::sqrt (std::max (0.0, B1)), w = 0.5 * (s0 + s1);
        const double b0 = 0.5 * (w + std::sqrt (std::max (0.0, w * w + B2))), b1 = 0.5 * (s0 - s1), b2 = -B2 / (4.0 * b0);

        if (bell.gainDb > 0.0)
            return { b0, b1, b2, m.a1, m.a2 };

        return { 1.0 / b0, m.a1 / b0, m.a2 / b0, b1 / b0, b2 / b0 };
    }

    // Two channels of one second-order section; new numbers slide in
    class Section
    {
    public:
        void reset()   { s1 = s2 = {}; fresh = true; }

        void set (const Coefs& c, int steps)
        {
            goal = c;
            left = fresh ? 0 : steps;
            if (left <= 0)
                now = goal;
            fresh = false;
        }

        double process (size_t side, double x)
        {
            if (left > 0 && side == 0)
            {
                const double f = 1.0 / left--;
                now.b0 += (goal.b0 - now.b0) * f;
                now.b1 += (goal.b1 - now.b1) * f;
                now.b2 += (goal.b2 - now.b2) * f;
                now.a1 += (goal.a1 - now.a1) * f;
                now.a2 += (goal.a2 - now.a2) * f;
            }

            const double y = now.b0 * x + s1[side];
            s1[side] = now.b1 * x - now.a1 * y + s2[side];
            s2[side] = now.b2 * x - now.a2 * y;
            return y;
        }

    private:
        Coefs now, goal;
        std::array<double, 2> s1 {}, s2 {};
        int left = 0;
        bool fresh = true;
    };

    // ----------------------------------------------------------------- stage

    // One side of the transistor and the valve stage. Both hear the treble
    // louder than the bass: a shelf in front of the curve and its mirror behind.
    class StageSide
    {
    public:
        void prepare (double sampleRate)
        {
            rate = sampleRate;
            const auto& t = tuning();
            const double g = std::tan (pi * t.leanHz / rate);
            lean = g / (1.0 + g);
            const double h = std::tan (pi * t.valveLeanHz / rate);
            valveLean = h / (1.0 + h);
            attack = 1.0 - std::exp (-1000.0 / (t.attackMs * rate));
            release = 1.0 - std::exp (-1000.0 / (t.releaseMs * rate));
            block = std::exp (-2.0 * pi * 5.0 / rate);
            reset();
        }

        void reset()
        {
            over.reset();
            in = out = dcIn = dcOut = levelDb = 0.0;
        }

        // push: gain of the Push knob in dB
        double process (Stage stage, double x, double pushDb)
        {
            if (stage == Stage::clean)
                return x * dbToGain (0.2 * pushDb);

            const auto& t = tuning();
            return stage == Stage::transistor ? transistor (x, pushDb, t) : valve (x, pushDb, t);
        }

    private:
        // Shelf that lifts everything above its corner by `gain`
        static double shelf (double x, double c, double gain, double& s)
        {
            const double v = (x - s) * c, low = v + s;
            s = low + v;
            return low + gain * (x - low);
        }

        // ... and the filter that takes it back
        static double mirror (double y, double c, double gain, double& s)
        {
            // y = low + gain (x - low) with low = c x + (1 - c) s, solved for x
            const double k = (1.0 - gain) * c + gain, x = (y - (1.0 - gain) * (1.0 - c) * s) / k;
            s += 2.0 * c * (x - s);
            return x;
        }

        double transistor (double x, double pushDb, const Tuning& t)
        {
            // level control, then the curve
            const double lift = dbToGain (t.leanDb);
            x = shelf (x * dbToGain (t.pushBefore * pushDb), lean, lift, in);
            const double db = 20.0 * std::log10 (std::abs (x) + 1.0e-6), over0 = (db - t.squeezeAtDb) / t.squeezeKneeDb;
            const double want = t.squeeze * t.squeezeKneeDb * (over0 > 30.0 ? over0 : std::log1p (std::exp (over0)));
            levelDb += (want - levelDb) * (want > levelDb ? attack : release);
            x *= dbToGain (t.transistorDb - levelDb + (1.0 - t.pushBefore) * pushDb);

            const double y = over.process (x, [&t] (double v) { return bend (v, t.transistorTop, t.transistorBottom, t.transistorHard, t.transistorHard); });
            return unoffset (mirror (y, lean, lift, out)) * dbToGain (-0.4 * pushDb);
        }

        double valve (double x, double pushDb, const Tuning& t)
        {
            const double lift = dbToGain (t.valveLeanDb);
            x = shelf (x * dbToGain (pushDb), valveLean, lift, in);
            const double y = over.process (x, [&t] (double v) { return bend (v, t.valveTop, t.valveBottom, t.valveHardTop, t.valveHardBottom); });
            return unoffset (mirror (y, valveLean, lift, out)) * dbToGain (t.valveDb - 0.4 * pushDb);
        }

        // Straight for small values, full at `top` and `-bottom`
        static double bend (double v, double top, double bottom, double hardTop, double hardBottom)
        {
            const double limit = v > 0.0 ? top : bottom, n = v > 0.0 ? hardTop : hardBottom, r = std::abs (v) / limit;
            return r < 0.05 ? v : v / std::pow (1.0 + std::pow (r, n), 1.0 / n);
        }

        double unoffset (double x)
        {
            dcOut = x - dcIn + block * dcOut;
            dcIn = x;
            return dcOut;
        }

        filter::Oversampler over;
        double rate = 44100.0, lean = 0.1, valveLean = 0.1, attack = 1.0, release = 1.0, block = 0.999;
        double in = 0.0, out = 0.0, dcIn = 0.0, dcOut = 0.0, levelDb = 0.0;
    };

    // ------------------------------------------------------------- processor

    class Processor
    {
    public:
        void prepare (double sampleRate)
        {
            rate = sampleRate;
            head.prepare (rate);
            tail.prepare (rate);

            for (auto& s : stages)
                s.prepare (rate);

            int size = 1;
            while (size < longestGapMs / 1000.0 * rate + 4)
                size *= 2;
            gapMask = size - 1;

            for (auto& g : gap)
                g.assign ((size_t) size, 0.0f);

            glide = 1.0 - std::exp (-1.0 / (0.01 * rate));
            reset();
        }

        void reset()
        {
            head.reset();
            tail.reset();

            for (auto& s : stages)  s.reset();
            for (auto& s : sections) s.reset();
            for (auto& g : gap)     std::fill (g.begin(), g.end(), 0.0f);

            gapWrite = 0;
            heard = 0.0;
            back = 1.0;
            fadeIn = 1.0;
            fresh = true;
        }

        void setSettings (const Settings& s)
        {
            aim = s;
            aim.sheet = std::clamp (s.sheet, 0, sheets - 1);

            if (fresh)
            {
                sheet = aim.sheet;
                stage = aim.stage;
            }

            tail.set (sheet, aim.fade, std::clamp (aim.drift, 0.0, 1.0), aim.driftHz);

            const double b = std::clamp (aim.blend, 0.0, 1.0), spread = (1.0 - std::clamp (aim.spread, 0.0, 1.0)) * pi / 4.0;
            const double turn = std::clamp (aim.turn, -45.0, 45.0) * pi / 180.0, level = dbToGain (aim.levelDb);
            // the reverb comes in a little later than the number says
            const double wet = b * (1.0 - 0.2 * std::pow (1.0 - b, 4.0)) * level;
            const double own = std::cos (spread) * wet, other = std::sin (spread) * wet, less = std::cos (turn), more = std::sin (std::abs (turn));
            Gains to;
            to.dry = std::sqrt (1.0 - b * b);
            to.push = aim.pushDb;

            if (turn >= 0.0)
                to.wet = { own * less, other * less, other + own * more, own + other * more };
            else
                to.wet = { own + other * more, other + own * more, other * less, own * less };

            goal = to;
            gapAim = std::clamp (aim.gapMs, 0.0, longestGapMs) / 1000.0 * rate;
            duckAt = aim.duckAtDb >= 0.0 ? 1.0e9 : dbToGain (aim.duckAtDb);
            setSections();

            if (fresh)
            {
                now = goal;
                gapNow = std::round (gapAim);
            }

            fresh = false;
        }

        // data: one or two channels
        void process (float* const* data, int numChannels, int n)
        {
            for (int i = 0; i < n; ++i)
            {
                const double l = data[0][i], r = numChannels > 1 ? data[1][i] : l;
                now.slide (goal, glide);

                // another sheet, another stage or another Gap: out and in within 20 ms
                const bool change = sheet != aim.sheet || stage != aim.stage || std::round (gapAim) != gapNow;
                fadeIn = std::clamp (fadeIn + (change ? -1.0 : 1.0) / (0.01 * rate), 0.0, 1.0);

                if (change && fadeIn <= 0.0)
                {
                    sheet = aim.sheet;
                    stage = aim.stage;
                    gapNow = std::round (gapAim);
                    for (auto& s : stages)
                        s.reset();
                    tail.set (sheet, aim.fade, std::clamp (aim.drift, 0.0, 1.0), aim.driftHz);
                }

                duck (std::max (std::abs (l), std::abs (r)), i);

                std::array<double, 2> x { l, r }, early {}, toTail {}, late {};

                for (size_t s = 0; s < 2; ++s)
                {
                    double v = x[s];
                    if (stage == Stage::valve)
                        v = bassCut (s, v);
                    v = stages[s].process (stage, v, now.push);
                    if (stage != Stage::valve)
                        v = bassCut (s, v);

                    for (size_t k = 2; k < sections.size(); ++k)
                        v = sections[k].process (s, v);

                    gap[s][(size_t) gapWrite] = (float) v;
                    x[s] = gap[s][(size_t) ((gapWrite - (int) gapNow) & gapMask)];
                }

                gapWrite = (gapWrite + 1) & gapMask;
                head.process (sheet, x, early, toTail);
                tail.process (toTail, late);

                const double a = (early[0] + late[0]) * fadeIn, b = (early[1] + late[1]) * fadeIn;

                if (numChannels > 1)
                {
                    data[0][i] = (float) (now.dry * l + now.wet[0] * a + now.wet[1] * b);
                    data[1][i] = (float) (now.dry * r + now.wet[2] * a + now.wet[3] * b);
                }
                else
                    data[0][i] = (float) (now.dry * l + now.wet[0] * a + now.wet[1] * b);
            }
        }

        // For the fit of the stages: one stage alone
        double stageOnly (size_t side, Stage which, double x, double pushDb) { return stages[side].process (which, x, pushDb); }

    private:
        static constexpr double longestGapMs = 250.0;

        struct Gains
        {
            double dry = 0.0, push = 0.0;
            std::array<double, 4> wet {};       // left from left, left from right, right from left, right from right

            void slide (const Gains& to, double f)
            {
                dry += (to.dry - dry) * f;
                push += (to.push - push) * f;
                for (size_t i = 0; i < 4; ++i)
                    wet[i] += (to.wet[i] - wet[i]) * f;
            }
        };

        double rate = 44100.0, glide = 0.01;
        Settings aim;
        int sheet = 0;
        Stage stage = Stage::clean;
        Head head;
        Tail tail;
        std::array<StageSide, 2> stages;
        std::array<Section, 6> sections;        // Bass Cut, Bass Cut, Treble Cut, Treble Cut, bell, bell
        std::array<std::vector<float>, 2> gap;
        int gapMask = 0, gapWrite = 0;
        double gapAim = 0.0, gapNow = 0.0, fadeIn = 1.0;
        Gains now, goal;
        double heard = 0.0, back = 1.0, duckAt = 1.0e9;
        bool fresh = true;

        // What the sections were made for
        struct Made
        {
            double bassHz = 0.0, trebleHz = 0.0;
            int bassPoles = 0, treblePoles = 0;
            std::array<Bell, 2> bells {};
            bool operator== (const Made&) const = default;
        };

        Made made;

        double bassCut (size_t side, double v) { return sections[1].process (side, sections[0].process (side, v)); }

        void setSections()
        {
            const Made wish { aim.bassCutHz, aim.trebleCutHz, aim.bassPoles, aim.treblePoles, aim.bells };

            if (! fresh && wish == made)
                return;

            const int steps = (int) (0.01 * rate);
            const double low = std::clamp (aim.bassCutHz, 5.0, 2000.0), high = std::clamp (aim.trebleCutHz, 200.0, std::min (20000.0, rate * 0.49));
            sections[0].set (aim.bassPoles == 1 ? highPass1 (low, rate) : highPass2 (low, rate), steps);
            sections[1].set (aim.bassPoles == 4 ? highPass2 (low, rate) : Coefs {}, steps);
            sections[2].set (aim.treblePoles == 1 ? lowPass1 (high, rate) : lowPass2 (high, rate), steps);
            sections[3].set (aim.treblePoles == 4 ? lowPass2 (high, rate) : Coefs {}, steps);

            for (size_t k = 0; k < 2; ++k)
                sections[4 + k].set (bellOf (aim.bells[k], rate), steps);

            made = wish;
        }

        // While the input is over the level, the knob stands at the duck fade;
        // after that it goes back along the knob within the return time
        void duck (double peak, int i)
        {
            heard = std::max (peak, heard * (1.0 - 1.0 / (0.005 * rate)));

            if (heard > duckAt)
                back = 0.0;
            else if (back < 1.0)
                back = std::min (1.0, back + 1000.0 / (std::max (1.0, aim.duckReturnMs) * rate));

            if ((i & 31) == 0)
            {
                double extra = 0.0;

                if (back < 1.0 && aim.duckFade < aim.fade)
                {
                    const double knob = aim.duckFade + back * (aim.fade - aim.duckFade);
                    extra = std::max (0.0, duckLoss (knob) - (aim.fade >= 1.0 ? 0.0 : 60.0 / fadeSeconds (aim.fade))) * tuning().duckShare[(size_t) sheet];
                }

                tail.setDuck (extra);
            }
        }
    };
}
