#pragma once

// The wavetable synth "Marquetry", without engine or JUCE code: a module of
// the modular synth engine (ModularDsp.h) and its rack. The tables are
// computed here from formulas, there are no files: each is a row of
// spectra, and Position moves through the row. Every spectrum is kept as a
// wave with 512, 256, 128 ... harmonics; the oscillator reads the richest
// one whose top harmonic, folded back at twice the sample rate, still lands
// above the audible range.

#include "ModularDsp.h"

#include <complex>
#include <cstring>
#include <thread>

namespace dawd::marquetry
{
    constexpr int frames = 65;           // waves in a table
    constexpr int harmonics = 512;       // of the richest version
    constexpr int levels = 10;           // 512, 256 ... 1 harmonics

    enum class Table { shapes, pulse, stack, reset, steps, fold, twist, whistle, vowels, glass, mosaic, count };

    inline const std::vector<std::string>& tableNames()
    {
        static const std::vector<std::string> n { "Shapes", "Pulse", "Stack", "Reset", "Steps", "Fold", "Twist", "Whistle", "Vowels", "Glass", "Mosaic" };
        return n;
    }

    // Length of the waves of a level: eight samples or more for its top
    // harmonic, four in the richest one
    constexpr int sizeOf (int level) { return std::clamp ((8 * harmonics) >> level, 512, 4 * harmonics); }

    using Complex = std::complex<double>;
    using Spectrum = std::vector<Complex>;   // [k]: harmonic k, the wave is 2 Re sum c e^(2 pi i k x)

    // In place, the length is a power of two up to 4 * harmonics. sign -1: wave to spectrum (times
    // the length), +1: spectrum to wave
    inline void fft (std::vector<Complex>& x, int sign)
    {
        constexpr size_t most = 4 * harmonics;
        static const std::vector<Complex> circle = []
        {
            std::vector<Complex> c (most / 2);

            for (size_t k = 0; k < c.size(); ++k)
                c[k] = std::polar (1.0, 2.0 * rung::pi * (double) k / (double) most);

            return c;
        }();

        const size_t n = x.size();

        for (size_t i = 1, j = 0; i < n; ++i)
        {
            size_t bit = n >> 1;

            for (; j & bit; bit >>= 1)
                j ^= bit;

            j ^= bit;

            if (i < j)
                std::swap (x[i], x[j]);
        }

        for (size_t half = 1; half < n; half *= 2)
        {
            for (size_t at = 0; at < n; at += 2 * half)
                for (size_t k = 0; k < half; ++k)
                {
                    // written out: the product of std::complex looks for NaN
                    const Complex t = circle[k * (most / 2 / half)], a = x[at + k], c = x[at + k + half];
                    const double re = t.real(), im = sign * t.imag();
                    const Complex b { c.real() * re - c.imag() * im, c.real() * im + c.imag() * re };
                    x[at + k] = a + b;
                    x[at + k + half] = a - b;
                }
        }
    }

    //==========================================================================
    // Spectra of the tables

    // Straight pieces of one slope with jumps: {place 0 ... 1, height}
    inline Spectrum fromJumps (const std::vector<std::pair<double, double>>& jumps)
    {
        Spectrum c (harmonics + 1);

        for (auto& [place, height] : jumps)
        {
            const Complex turn = std::polar (1.0, -2.0 * rung::pi * place);
            Complex at = height;

            for (size_t k = 1; k <= harmonics; ++k)
                c[k] += (at *= turn) / Complex (0.0, 2.0 * rung::pi * (double) k);
        }

        return c;
    }

    // A wave without jumps, as a function of 0 ... 1; size: samples to take
    template <typename Wave>
    Spectrum fromWave (size_t size, Wave&& wave)
    {
        std::vector<Complex> x (size);

        for (size_t i = 0; i < x.size(); ++i)
            x[i] = wave ((double) i / (double) x.size());

        fft (x, -1);
        Spectrum c (harmonics + 1);

        for (size_t k = 0; k <= harmonics && k < size / 2; ++k)
            c[k] = x[k] / (double) size;

        return c;
    }

    // Sines with these levels
    template <typename Level>
    Spectrum fromLevels (Level&& level)
    {
        Spectrum c (harmonics + 1);

        for (int k = 1; k <= harmonics; ++k)
            c[(size_t) k] = Complex (0.0, -0.5 * level (k));

        return c;
    }

    // From one value to the next over a row, t = 0 ... 1
    template <size_t size>
    double along (const std::array<double, size>& row, double t)
    {
        const double at = t * (double) (size - 1);
        const size_t i = std::min ((size_t) at, size - 2);
        return row[i] + (at - (double) i) * (row[i + 1] - row[i]);
    }

    // t: Position, 0 ... 1
    inline Spectrum spectrumOf (Table table, double t)
    {
        constexpr double turn = 2.0 * rung::pi;

        switch (table)
        {
            case Table::shapes:   // sine, triangle, saw, square
                return fromLevels ([t] (int k)
                {
                    const bool odd = k % 2 == 1;
                    return along (std::array { k == 1 ? 1.0 : 0.0, odd ? (k % 4 == 1 ? 1.0 : -1.0) / (k * k) : 0.0, 1.0 / k, odd ? 1.0 / k : 0.0 }, t);
                });

            case Table::pulse:    // from the square to a needle
            {
                const double width = 0.5 * std::pow (0.04, t);
                return fromJumps ({ { -0.5 * width, 2.0 }, { 0.5 * width, -2.0 } });
            }

            case Table::stack:    // five saws that move apart within the cycle
            {
                std::vector<std::pair<double, double>> jumps;

                for (double place : { 0.0, 0.5, -0.31, 0.19, -0.12 })
                    jumps.emplace_back (place * t, -1.0);

                return fromJumps (jumps);
            }

            case Table::reset:    // a saw of 1 to 9 times the pitch that starts anew with every cycle
            {
                const double ratio = 1.0 + 8.0 * t;
                std::vector<std::pair<double, double>> jumps { { 0.0, -2.0 * (ratio - (std::ceil (ratio) - 1.0)) } };

                for (int i = 1; i < ratio; ++i)
                    jumps.emplace_back (i / ratio, -2.0);

                return fromJumps (jumps);
            }

            case Table::steps:    // a sine as stairs, 48 steps down to 3
            {
                const double steps = 48.0 * std::pow (1.0 / 16.0, t);
                std::vector<std::pair<double, double>> jumps;
                double last = 0.0;

                for (int i = 0; i < steps; ++i)
                {
                    const double y = std::sin (turn * (i + 0.5) / steps);
                    jumps.emplace_back (i / steps, y - last);
                    last = y;
                }

                jumps.emplace_back (1.0, -last);
                return fromJumps (jumps);
            }

            case Table::fold:     // a sine folded over and over
                return fromWave (256, [t] (double x) { return std::sin ((1.0 + 15.0 * t) * std::sin (turn * x) + 0.8 * t); });

            case Table::twist:    // a sine bent by its third harmonic
                return fromWave (256, [t] (double x) { return std::sin (turn * x + 8.0 * t * std::sin (3.0 * turn * x)); });

            case Table::whistle:  // a ringing that starts with every cycle, 1 to 40 times the pitch
                return fromWave (4 * harmonics, [t] (double x) { return (1.0 - x) * (1.0 - x) * std::sin (turn * std::pow (40.0, t) * x); });

            case Table::vowels:   // oo, oh, ah, eh, ee, sung at 110 Hz
            {
                const std::array f { std::exp (along (std::array { std::log (300.0), std::log (500.0), std::log (730.0), std::log (530.0), std::log (270.0) }, t)),
                                     std::exp (along (std::array { std::log (870.0), std::log (900.0), std::log (1090.0), std::log (1840.0), std::log (2290.0) }, t)),
                                     std::exp (along (std::array { std::log (2240.0), std::log (2400.0), std::log (2440.0), std::log (2480.0), std::log (3010.0) }, t)) };
                return fromLevels ([&f] (int k)
                {
                    double y = 0.02;

                    for (size_t i = 0; i < f.size(); ++i)
                    {
                        const double off = (110.0 * k - f[i]) / (70.0 + 30.0 * (double) i);
                        y += (i == 0 ? 1.0 : i == 1 ? 0.7 : 0.4) / (1.0 + off * off);
                    }

                    return y / std::sqrt ((double) k);
                });
            }

            case Table::glass:    // the pitch and a band of prime harmonics that climbs
                return fromLevels ([t] (int k)
                {
                    for (int d = 2; d * d <= k; ++d)
                        if (k % d == 0)
                            return 0.0;

                    const double off = (std::log2 ((double) k) - 7.0 * t) / 1.1;
                    return std::exp (-off * off) + (k == 1 ? 0.4 : 0.0);
                });

            case Table::mosaic:   // nine thrown spectra, one flowing into the next
            {
                rung::Random random { 0x4d617271 };
                Spectrum c (harmonics + 1);

                for (int k = 1; k <= harmonics; ++k)
                {
                    std::array<double, 9> tiles;

                    for (auto& x : tiles)
                        x = std::pow (0.5 + 0.5 * random.next(), 4.0);

                    if (k == 1)
                        tiles.fill (0.5);

                    c[(size_t) k] = std::polar (along (tiles, t) / std::pow ((double) k, 0.7), rung::pi * random.next());
                }

                return c;
            }

            case Table::count: break;
        }

        return Spectrum (harmonics + 1);
    }

    //==========================================================================
    // All tables as waves, every one as loud as a saw of full height
    class Library
    {
    public:
        Library()
        {
            for (int l = 0; l < levels; ++l)
                waves[(size_t) l].resize ((size_t) Table::count * frames * stride (l));

            // the caller waits for them: four at once
            std::array<std::thread, 4> workers;

            for (int w = 0; w < 4; ++w)
                workers[(size_t) w] = std::thread ([this, w]
                {
                    for (int i = w; i < (int) Table::count * (frames + 1) / 2; i += 4)
                    {
                        const int t = i / ((frames + 1) / 2), f = 2 * (i % ((frames + 1) / 2));
                        draw (t, f, scaled (t, f), f + 1 < frames ? scaled (t, f + 1) : Spectrum (harmonics + 1));
                    }
                });

            for (auto& w : workers)
                w.join();
        }

        // From one wave of a table to the next. The first sample is the last
        // one of the wave again, two more follow behind it
        static size_t stride (int level) { return (size_t) sizeOf (level) + 3; }
        const float* wavesOf (int table, int level) const { return waves[(size_t) level].data() + (size_t) table * frames * stride (level); }

    private:
        static Spectrum scaled (int table, int frame)
        {
            Spectrum c = spectrumOf ((Table) table, frame / (frames - 1.0));
            double power = 0.0;

            for (size_t k = 1; k < c.size(); ++k)
                power += 2.0 * std::norm (c[k]);

            for (auto& v : c)
                v *= modular::full / std::sqrt (3.0 * power);

            return c;
        }

        // Two waves with one transform: one is its real, the other its imaginary part
        void draw (int table, int frame, const Spectrum& c, const Spectrum& d)
        {
            for (int l = 0; l < levels; ++l)
            {
                const size_t size = (size_t) sizeOf (l);
                std::vector<Complex> x (size);

                for (size_t k = 1; k <= (size_t) (harmonics >> l); ++k)
                {
                    x[k] = c[k] + Complex (-d[k].imag(), d[k].real());
                    x[size - k] = { c[k].real() + d[k].imag(), d[k].real() - c[k].imag() };
                }

                fft (x, 1);
                float* out = waves[(size_t) l].data() + ((size_t) table * frames + (size_t) frame) * stride (l);

                for (size_t i = 0; i < size + 3; ++i)
                {
                    const Complex y = x[(i + size - 1) % size];
                    out[i] = (float) y.real();

                    if (frame + 1 < frames)
                        out[stride (l) + i] = (float) y.imag();
                }
            }
        }

        std::array<std::vector<float>, levels> waves;
    };

    inline const Library& library()
    {
        static const Library l;   // about 25 MB, once for all voices
        return l;
    }

    //==========================================================================
    using Four = float __attribute__ ((vector_size (16)));   // GCC and Clang

    enum class Warp { off, pinch, lean, sync };

    class WaveModule : public modular::Module
    {
    public:
        // The knobs in the order of waveKind()
        enum Knob { table, position, fan, warp, amount, pitch, level, fm };

        void prepare (double rate, uint32_t seed) override
        {
            random.s = seed;
            begin = 0.5 + 0.5 * random.next();
            spread = random.next();
            slow = drift = 0.0;
            top = rate - 20000.0;
            lowCut = 1.0 - std::exp (-2.0 * rung::pi * 4.0 / rate);
            lib = &library();
            reset();
        }

        void reset() override
        {
            phase = begin;
            offset = residue = last = 0.0;
            fresh = true;
        }

        void control (const double* p, const modular::Context& c) override
        {
            // the wandering pitch of OscModule
            const double seconds = c.steps / c.rate, w = c.wander * c.wander;
            slow += -slow * seconds / 0.3 + random.next() * std::sqrt (seconds) * 5.5;
            drift += (slow - drift) * std::min (1.0, seconds / 0.03);
            const double hz = rung::midiHz (c.note + p[pitch] + w * (0.25 * spread + 0.012 * drift));
            step = std::min (0.45, hz / c.rate);
            highest = top / c.rate;

            const auto newWarp = (Warp) (int) p[warp];
            const double a = p[amount] / 100.0;
            // Pinch and Lean: the fastest place runs up to 12 times as fast as the wave. Sync: 1 to 8 cycles
            const double k = std::pow (12.0, a);
            const Moving goal { (frames - 1) * std::clamp (p[position] / 100.0 + c.place * p[fan] / 100.0, 0.0, 1.0),
                                p[level] / 100.0, p[fm] / (100.0 * modular::full), newWarp == Warp::sync ? std::exp2 (3.0 * a) : (k - 1.0) / (k + 1.0) };

            if (fresh || newWarp != mode)
                now.shape = goal.shape;   // another meaning

            if (fresh)
                now = goal;
            else if (newWarp != mode || (int) p[table] != wave)
                jumped = true;

            wave = (int) p[table];
            mode = newWarp;
            speed = mode == Warp::off ? 1.0 : mode == Warp::sync ? std::max (now.shape, goal.shape) : fastest (std::max (now.shape, goal.shape));
            slide = { (goal.position - now.position) / c.steps, (goal.level - now.level) / c.steps, (goal.fm - now.fm) / c.steps, (goal.shape - now.shape) / c.steps };
            fresh = false;
        }

        void process (const double* const* in, double* out, int n) override
        {
            switch (mode)
            {
                case Warp::off:   run<Warp::off> (in[0], out, n); break;
                case Warp::pinch: run<Warp::pinch> (in[0], out, n); break;
                case Warp::lean:  run<Warp::lean> (in[0], out, n); break;
                case Warp::sync:  run<Warp::sync> (in[0], out, n); break;
            }
        }

    private:
        struct Moving { double position, level, fm, shape; };

        static double fastest (double r) { return (1.0 + r) / (1.0 - r); }

        // A circle turned into itself: smooth, fast at 0 and slow at the other side
        static double pinched (double x, double r)
        {
            const double a = 2.0 * rung::pi * x;
            return x + std::atan (r * std::sin (a) / (1.0 - r * std::cos (a))) / rung::pi;
        }

        template <Warp how>
        void run (const double* bend, double* out, int n)
        {
            double fast = step;   // the fastest it gets in this block

            if (bend != nullptr)
            {
                double high = 0.0;

                for (int i = 0; i < n; ++i)
                    high = std::max (high, std::abs (bend[i]));

                fast = std::min (0.45, step * (1.0 + std::max (now.fm, now.fm + slide.fm * n) * high));
            }

            int l = 0;

            // a warped wave reaches a little beyond its fastest place
            while (l < levels - 1 && ((harmonics >> l) + (how == Warp::off ? 0 : 2)) * fast * speed > highest)
                ++l;

            const float* waves = lib->wavesOf (wave, l);
            const size_t stride = Library::stride (l), size = (size_t) sizeOf (l);

            for (int i = 0; i < n; ++i)
            {
                now.position += slide.position;
                now.level += slide.level;
                now.fm += slide.fm;
                now.shape += slide.shape;
                double x = phase, gain = 1.0;

                if constexpr (how == Warp::pinch)
                    x = pinched (x, now.shape);
                else if constexpr (how == Warp::lean)
                    x = 0.25 + pinched (x - 0.25, now.shape);
                else if constexpr (how == Warp::sync)
                {
                    // quiet where the cycle starts anew, so there is no jump
                    double dip = std::cos (rung::pi * x);
                    dip *= dip;
                    dip *= dip;
                    gain = 1.0 - std::min (1.0, 8.0 * (now.shape - 1.0)) * dip * dip;
                    x *= now.shape;
                }

                x -= std::floor (x);
                const double at = x * (double) size;
                const size_t k = std::min ((size_t) at, size - 1);
                const size_t f = std::min ((size_t) std::max (now.position, 0.0), (size_t) frames - 2);
                const float mix = (float) (now.position - (double) f), z = (float) (at - (double) k);
                const float* a = waves + f * stride + k;
                const float* b = a + stride;

                // a cubic through four samples, of both waves at once
                const float z1 = z + 1.0f, z2 = z - 1.0f, z3 = z - 2.0f;
                const Four weight { z * z2 * z3 * (-1.0f / 6.0f), z1 * z2 * z3 * 0.5f, z1 * z * z3 * -0.5f, z1 * z * z2 * (1.0f / 6.0f) };
                Four from, to;
                std::memcpy (&from, a, sizeof (Four));
                std::memcpy (&to, b, sizeof (Four));
                const Four y = weight * (from + mix * (to - from));
                double v = gain * ((y[0] + y[1]) + (y[2] + y[3]));

                if (jumped)   // another table or warp: from the last sample to the new wave
                {
                    residue = last - v;
                    jumped = false;
                }

                last = v + residue;
                residue *= 0.995;
                offset += lowCut * (last - offset);   // warped waves are not centred
                out[i] = now.level * (last - offset);

                // as in OscModule: the frequency never turns round
                phase += bend == nullptr ? step : std::clamp (step * (1.0 + now.fm * bend[i]), 0.0, 0.45);
                phase -= phase >= 1.0 ? 1.0 : 0.0;
            }

            residue = std::abs (residue) < 1.0e-9 ? 0.0 : residue;
        }

        const Library* lib = nullptr;
        rung::Random random;
        Moving now {}, slide {};
        Warp mode = Warp::off;
        int wave = 0;
        double begin = 0.0, spread = 0.0, slow = 0.0, drift = 0.0, top = 0.0, highest = 0.0, lowCut = 0.0;
        double phase = 0.0, step = 0.0, speed = 1.0, offset = 0.0, residue = 0.0, last = 0.0;
        bool fresh = true, jumped = false;
    };

    inline modular::Kind waveKind (Table table, double level)
    {
        using namespace modular;
        return { "Wavetable", { choice ("Table", "Table", tableNames(), (int) table), percent ("Position", "Position", 0.0), percent ("Fan", "Fan", 0.0),
                                choice ("Warp", "Warp", { "Off", "Pinch", "Lean", "Sync" }), percent ("Amount", "Warp Amount", 0.0),
                                { "Pitch", "Pitch", "st", -36.0, 36.0, 0.0, 0.0, 2 }, percent ("Level", "Level", level), percent ("Fm", "FM", 0.0) },
                 { "FM" }, true, false, make<WaveModule>() };
    }

    // Two waves and noise into one filter, two LFOs and two envelopes
    inline modular::Rack marquetryRack()
    {
        using namespace modular;
        Rack r;
        r.slots.push_back ({ waveKind (Table::shapes, 100.0), "wave1", "Wave 1", "", " 1" });
        r.slots.push_back ({ waveKind (Table::vowels, 0.0), "wave2", "Wave 2", "", " 2" });
        r.slots.push_back ({ noiseKind(), "noise", "Noise", "Noise ", "" });
        r.slots.push_back ({ multiKind(), "multi", "Filter", "Filter ", "" });
        r.slots.back().kind.params[0].start = r.slots.back().kind.params[0].high;   // open

        for (std::string n : { "1", "2" })
            r.slots.push_back ({ lfoKind(), "lfo" + n, "LFO " + n, "LFO ", " " + n });

        for (std::string n : { "1", "2" })
            r.slots.push_back ({ envelopeKind(), "env" + n, "Env " + n, "Env ", " " + n });

        r.slots.push_back ({ ampKind(), "amp", "Amp", "Amp ", "" });
        r.cables = { { "Wave 1", "Filter" }, { "Wave 2", "Filter" }, { "Noise", "Filter" }, { "Filter", "Amp" } };
        return std::move (r).finish();
    }
}
