#pragma once

// Granular synth "Scree" on the modular engine (ModularDsp.h), without engine
// or JUCE code. A note is a stream of grains: short pieces of a recording,
// each with its own place, pitch and direction, faded in and out.
//
// Material is that recording: one of four that are computed here (Choir,
// Strings, Glass, Breath: five seconds that change on the way, on middle C)
// or a sample of the user. It is kept in halved copies (levels); a grain
// that plays faster reads a level that has nothing above the audible range
// left, so high notes do not alias.
//
// The place of a grain is set when it starts, so Position can jump without a
// click; the pitch moves on within the grain (bend, glide, routes).

#include "ModularDsp.h"

#include <array>

namespace dawd::scree
{
    constexpr double pi = rung::pi;
    constexpr int maxGrains = 32;
    constexpr double maxOverlap = 20.0;       // grains at once on average; Density gives way
    constexpr double shortestFade = 0.0005;   // seconds, so that no grain clicks
    constexpr int middleC = 60;

    //==========================================================================
    class Material
    {
    public:
        // Brings the loudest tenth of a second to the same loudness
        Material (std::vector<float> samples, double sampleRate) : rate (sampleRate)
        {
            const size_t size = std::max<size_t> (1, (size_t) (0.1 * rate));
            double loudest = 0.0;

            for (size_t at = 0; at < samples.size(); at += size)
            {
                double sum = 0.0;

                for (size_t i = at; i < std::min (samples.size(), at + size); ++i)
                    sum += (double) samples[i] * samples[i];

                loudest = std::max (loudest, sum / (double) size);
            }

            const double gain = loudest > 1.0e-12 ? 0.8 / std::sqrt (loudest) : 0.0;

            for (auto& x : samples)
                x = (float) (gain * x);

            levels.push_back (std::move (samples));

            while (levels.size() < 8 && levels.back().size() > 64)
                levels.push_back (halved (levels.back()));
        }

        double seconds() const { return (double) levels[0].size() / rate; }

        // Level for a grain that takes `step` seconds of material per second
        // at a playing rate: at most one of its samples per sample
        int levelFor (double step, double playingRate) const
        {
            const double each = step * rate / playingRate;
            return std::clamp ((int) std::ceil (std::log2 (std::max (each, 1.0e-6)) - 1.0e-6), 0, (int) levels.size() - 1);
        }

        const std::vector<float>& level (int l) const { return levels[(size_t) l]; }
        double rateOf (int l) const { return rate / (double) (1 << l); }

    private:
        // Half the rate, 63 taps
        static std::vector<float> halved (const std::vector<float>& in)
        {
            constexpr int reach = 31;
            static const auto taps = []
            {
                std::array<double, reach + 1> h {};
                double sum = 0.0;

                for (int i = 0; i <= reach; ++i)
                {
                    const double w = 0.42 + 0.5 * std::cos (pi * i / (reach + 1)) + 0.08 * std::cos (2.0 * pi * i / (reach + 1));
                    h[(size_t) i] = w * (i == 0 ? 0.46 : std::sin (0.46 * pi * i) / (pi * i));
                    sum += (i == 0 ? 1.0 : 2.0) * h[(size_t) i];
                }

                for (auto& x : h)
                    x /= sum;

                return h;
            }();

            const long size = (long) in.size();
            std::vector<float> out ((in.size() + 1) / 2);

            for (long i = 0; i < (long) out.size(); ++i)
            {
                double y = taps[0] * in[(size_t) (2 * i)];

                for (long k = 1; k <= reach; ++k)
                    y += taps[(size_t) k] * ((2 * i - k >= 0 ? in[(size_t) (2 * i - k)] : 0.0f) + (2 * i + k < size ? in[(size_t) (2 * i + k)] : 0.0f));

                out[(size_t) i] = (float) y;
            }

            return out;
        }

        double rate;
        std::vector<std::vector<float>> levels;
    };

    //==========================================================================
    // The computed ones

    constexpr double ownRate = 44100.0, ownSeconds = 5.0;

    // Sum of sines whose levels move: level (partial, seconds), every 128 samples
    template <typename Level>
    void addSines (std::vector<float>& out, const std::vector<double>& hz, double vibratoHz, double vibratoCents, rung::Random& random, Level level)
    {
        constexpr size_t block = 128;
        const double shift = pi * random.next();

        for (size_t p = 0; p < hz.size(); ++p)
        {
            double phase = 0.5 + 0.5 * random.next(), now = level ((int) p, 0.0);

            for (size_t at = 0; at < out.size(); at += block)
            {
                const size_t end = std::min (out.size(), at + block);
                const double t = (double) end / ownRate, goal = level ((int) p, t), slide = (goal - now) / (double) block;
                const double f = hz[p] * std::exp2 (vibratoCents / 1200.0 * std::sin (2.0 * pi * vibratoHz * t + shift));

                if (f > 20000.0 || (now < 1.0e-5 && goal < 1.0e-5))
                {
                    phase += f / ownRate * (double) (end - at);
                    phase -= std::floor (phase);
                    now = goal;
                    continue;
                }

                // a turning pointer, set anew every block
                const double w = 2.0 * pi * f / ownRate, c = std::cos (w), s = std::sin (w);
                double x = std::cos (2.0 * pi * phase), y = std::sin (2.0 * pi * phase);

                for (size_t i = at; i < end; ++i)
                {
                    out[i] += (float) (now * y);
                    now += slide;
                    const double nx = x * c - y * s;
                    y = x * s + y * c;
                    x = nx;
                }

                phase += f / ownRate * (double) (end - at);
                phase -= std::floor (phase);
                now = goal;
            }
        }
    }

    // Between the values of a list spread over the length
    template <size_t n>
    double along (const std::array<double, n>& v, double t)
    {
        const double at = std::clamp (t / ownSeconds, 0.0, 1.0) * (double) (n - 1);
        const size_t i = std::min (n - 2, (size_t) at);
        const double x = at - (double) i, s = x * x * (3.0 - 2.0 * x);
        return v[i] + s * (v[i + 1] - v[i]);
    }

    inline std::vector<double> harmonics (double f, int n)
    {
        std::vector<double> hz;

        for (int k = 1; k <= n; ++k)
            hz.push_back (k * f);

        return hz;
    }

    // Five voices that sing one vowel after the other: oo, oh, ah, eh, ee
    inline std::vector<float> choir (double root)
    {
        std::vector<float> out ((size_t) (ownSeconds * ownRate));
        rung::Random random;

        for (double cents : { -9.0, -4.0, 0.0, 5.0, 10.0 })
        {
            const auto hz = harmonics (root * std::exp2 (cents / 1200.0), 36);
            addSines (out, hz, 5.2 + 0.5 * random.next(), 12.0, random, [&] (int p, double t)
            {
                const double f = hz[(size_t) p], one = along<5> ({ 330, 480, 760, 560, 310 }, t), two = along<5> ({ 800, 900, 1250, 1850, 2300 }, t);
                const auto peak = [f] (double centre, double width) { const double d = (f - centre) / width; return 1.0 / (1.0 + d * d); };
                return (peak (one, 110.0) + 0.5 * peak (two, 140.0) + 0.16 * peak (2800.0, 260.0) + 0.05 * peak (3700.0, 400.0) + 0.004) / std::sqrt (1.0 + p);
            });
        }

        return out;
    }

    // Four bowed strings that grow bright and dark again
    inline std::vector<float> strings (double root)
    {
        std::vector<float> out ((size_t) (ownSeconds * ownRate));
        rung::Random random;

        for (double cents : { -7.0, -2.0, 3.0, 8.0 })
            addSines (out, harmonics (root * std::exp2 (cents / 1200.0), 60), 4.6 + 0.6 * random.next(), 7.0, random, [] (int p, double t)
            {
                const double top = along<5> ({ 4, 14, 40, 12, 5 }, t);   // the partial from which on it falls
                return std::exp (-(p + 1) / top) / (1.0 + p) * (p % 5 == 4 ? 0.4 : 1.0);
            });

        double last = 0.0;

        for (auto& x : out)
        {
            const double n = random.next();
            x += (float) (0.03 * (n - last));   // the bow
            last = n;
        }

        return out;
    }

    // A glass bar struck six times, each time at another place
    inline std::vector<float> glass (double root)
    {
        std::vector<float> out ((size_t) (ownSeconds * ownRate));
        rung::Random random;
        std::vector<double> hz;

        for (double ratio : { 1.0, 2.0, 2.756, 4.07, 5.404, 8.933, 13.34 })
            for (double cents : { -3.0, 3.0 })
                hz.push_back (root * ratio * std::exp2 (cents / 1200.0));

        addSines (out, hz, 0.0, 0.0, random, [] (int p, double t)
        {
            const double each = ownSeconds / 6.0;
            const int strike = std::min (5, (int) (t / each));
            const double since = t - strike * each, place = 0.12 + 0.07 * strike;
            const double height = std::abs (std::sin (pi * place * (p / 2 + 1))) / (1.0 + 0.5 * (p / 2));
            return height * std::min (1.0, since / 0.003) * std::exp (-since * (2.0 + 1.6 * (p / 2))) * std::min (1.0, (each - since) / 0.01);
        });

        return out;
    }

    // Air blown over a pipe: noise with narrow peaks on the harmonics
    inline std::vector<float> breath (double root)
    {
        std::vector<float> out ((size_t) (ownSeconds * ownRate));
        rung::Random random;

        for (int k = 1; k <= 8; ++k)
        {
            // two-pole resonance
            const double w = 2.0 * pi * root * k / ownRate, r = std::exp (-pi * (6.0 + 3.0 * k) / ownRate), a = 2.0 * r * std::cos (w), b = -r * r;
            double y1 = 0.0, y2 = 0.0;

            for (size_t i = 0; i < out.size() + 4410; ++i)
            {
                const double y = (1.0 - r) * random.next() + a * y1 + b * y2;
                y2 = y1;
                y1 = y;

                if (i >= 4410)   // after it has settled
                {
                    const double t = (double) (i - 4410) / ownRate, top = along<5> ({ 1.2, 3.0, 1.6, 6.0, 2.0 }, t);
                    out[i - 4410] += (float) (6.0 * y * std::sqrt ((double) k) * std::exp (-k / top));
                }
            }
        }

        double low = 0.0;

        for (size_t i = 0; i < out.size(); ++i)
        {
            low += 0.25 * (random.next() - low);
            out[i] += (float) (low * along<5> ({ 0.04, 0.02, 0.07, 0.03, 0.06 }, (double) i / ownRate));
        }

        return out;
    }

    // What the grains of one instrument read. sample: null = none; the one
    // who owns it changes it only between two calls of Synth::render
    struct Shelf
    {
        std::array<std::shared_ptr<const Material>, 4> own;
        const Material* sample = nullptr;

        Shelf() : own (computed()) {}

        // Computed once for all instruments
        static const std::array<std::shared_ptr<const Material>, 4>& computed()
        {
            static const std::array<std::shared_ptr<const Material>, 4> all = []
            {
                const double root = rung::midiHz (middleC);
                const auto keep = [] (std::vector<float> v) { return std::make_shared<const Material> (std::move (v), ownRate); };
                return std::array<std::shared_ptr<const Material>, 4> { keep (choir (root)), keep (strings (root)), keep (glass (root)), keep (breath (root)) };
            }();
            return all;
        }
    };

    //==========================================================================
    class GrainsModule : public modular::Module
    {
    public:
        enum Knob { source, position, scan, spray, size, density, scatter, smooth, skew, pitch, spread, octaves, reverse, keys, root, level, count };

        explicit GrainsModule (std::shared_ptr<const Shelf> s) : shelf (std::move (s)) {}

        void prepare (double, uint32_t seed) override { random.s = seed; }

        void reset() override
        {
            for (auto& g : grains)
                g.left = 0;

            fresh = true;
        }

        void start (double) override
        {
            travelled = wait = 0.0;   // the first grain at once
        }

        void control (const double* p, const modular::Context& c) override
        {
            const int s = (int) p[source];
            const Material* now = s < (int) shelf->own.size() ? shelf->own[(size_t) s].get() : shelf->sample;

            if (now != material)
            {
                // grains of the one before have nothing to read any more
                for (auto& g : grains)
                    g.left = 0;

                material = now;
            }

            std::copy (p, p + count, knobs.begin());
            rate = c.rate;
            const double home = s < (int) shelf->own.size() ? middleC : p[root];
            ratio = std::exp2 ((p[keys] / 100.0 * (c.note - home) + p[pitch]) / 12.0);
            travelled += p[scan] / 100.0 * c.steps / c.rate;
            const double goal = modular::full * p[level] / 100.0;

            if (fresh)
                height = goal;

            fresh = false;
            slide = (goal - height) / c.steps;

            for (auto& g : grains)
                if (g.left > 0)
                    g.step = g.own * ratio * material->rateOf (g.level) / rate;
        }

        void process (const double* const*, double* out, int n) override
        {
            std::fill (out, out + n, 0.0);

            if (material == nullptr)
                return;

            for (int at = 0; at < n;)
            {
                if (wait < 1.0)
                {
                    begin();
                    // Scatter 100 %: anything from none to twice the way to the next one
                    wait += std::max (1.0, rate / dense() * (1.0 + knobs[scatter] / 100.0 * random.next()));
                }

                const int run = std::min (n - at, std::max (1, (int) wait));

                for (auto& g : grains)
                    if (g.left > 0)
                        play (g, out + at, std::min (run, g.left));

                wait -= run;
                at += run;
            }

            for (int i = 0; i < n; ++i)
            {
                height += slide;
                out[i] *= height;
            }
        }

    private:
        struct Grain
        {
            int left = 0, age = 0, level = 0;        // left, age: samples
            double at = 0.0, step = 0.0;             // in samples of the level
            double own = 1.0, gain = 1.0;            // its pitch as a ratio, below 0 backwards
            double in = 1.0, out = 1.0;              // 1 / length of the fades
        };

        double seconds() const { return knobs[size] / 1000.0; }
        double dense() const { return std::min (knobs[density], maxOverlap / seconds()); }

        void begin()
        {
            // the same number of draws for every grain, whatever the knobs say
            const double away = random.next(), bent = random.next(), up = 0.5 + 0.5 * random.next(), back = 0.5 + 0.5 * random.next();
            auto g = std::find_if (grains.begin(), grains.end(), [] (const Grain& x) { return x.left == 0; });

            if (g == grains.end())
                return;

            double own = std::exp2 (knobs[spread] / 1200.0 * bent);

            if (100.0 * up < knobs[octaves])
                own *= 2.0;

            const double whole = material->seconds(), step = own * ratio;
            const double length = std::min (seconds(), whole / step), span = length * step;   // of the material
            double place = knobs[position] / 100.0 * whole + travelled;

            if (place < 0.0 || place > whole)
                place -= whole * std::floor (place / whole);   // Scan starts over

            place = std::clamp (place + knobs[spray] / 1000.0 * away, 0.0, std::max (0.0, whole - span));

            g->level = material->levelFor (step, rate);
            const double levelRate = material->rateOf (g->level);
            const bool turned = 100.0 * back < knobs[reverse];
            g->own = turned ? -own : own;
            g->at = (turned ? place + span : place) * levelRate;
            g->step = g->own * ratio * levelRate / rate;
            g->left = std::max (1, (int) (length * rate));
            g->age = 0;

            // Fades: Smooth is their share of the grain, Skew moves the top
            const double share = 0.5 * knobs[smooth] / 100.0, lean = knobs[skew] / 100.0, least = std::min (0.5, shortestFade / length);
            const double in = std::max (least, share * (1.0 + lean)), out = std::max (least, share * (1.0 - lean));
            g->in = 1.0 / (in * g->left);
            g->out = 1.0 / (out * g->left);

            // As loud with many grains as with few: they add up like noise.
            // 13/35 is the mean power of a fade; a single one is not raised
            const double power = 1.0 - (in + out) * (1.0 - 13.0 / 35.0);
            g->gain = 1.0 / std::sqrt (std::max (1.0, dense() * length * power));
        }

        void play (Grain& g, double* out, int n)
        {
            const auto& x = material->level (g.level);
            const double last = (double) x.size() - 3.0;
            const auto fade = [] (double a) { return a >= 1.0 ? 1.0 : a * a * (3.0 - 2.0 * a); };

            for (int i = 0; i < n; ++i)
            {
                if (g.at >= 1.0 && g.at < last)
                {
                    // four points, third order
                    const auto k = (size_t) g.at;
                    const double f = g.at - (double) k, a = x[k - 1], b = x[k], c = x[k + 1], d = x[k + 2];
                    const double y = b + 0.5 * f * (c - a + f * (2.0 * a - 5.0 * b + 4.0 * c - d + f * (3.0 * (b - c) + d - a)));
                    out[i] += y * g.gain * fade ((g.age + 0.5) * g.in) * fade ((g.left - 0.5) * g.out);
                }

                g.at += g.step;
                ++g.age;
                --g.left;
            }
        }

        std::shared_ptr<const Shelf> shelf;
        const Material* material = nullptr;
        std::array<Grain, maxGrains> grains;
        std::array<double, count> knobs {};
        rung::Random random;
        double rate = 88200.0, ratio = 1.0, travelled = 0.0, wait = 0.0;   // wait: samples until the next grain
        double height = 0.0, slide = 0.0;
        bool fresh = true;
    };

    inline modular::Kind grainsKind (std::shared_ptr<const Shelf> shelf)
    {
        using namespace modular;
        ParamSpec root { "Root", "Root", "", 0.0, 127.0, (double) middleC, 0.0, 0 };
        root.target = false;
        return { "Grains",
                 { choice ("Source", "Source", { "Choir", "Strings", "Glass", "Breath", "Sample" }),
                   percent ("Position", "Position", 20.0),
                   { "Scan", "Scan", "%", -200.0, 200.0, 0.0 },
                   { "Spray", "Spray", "ms", 0.0, 2000.0, 60.0, 200.0 },
                   { "Size", "Size", "ms", 5.0, 1000.0, 120.0, 120.0 },
                   { "Density", "Density", "Hz", 0.5, 200.0, 30.0, 20.0 },
                   percent ("Scatter", "Scatter", 50.0),
                   percent ("Smooth", "Smooth", 100.0),
                   { "Skew", "Skew", "%", -100.0, 100.0, 0.0 },
                   { "Pitch", "Pitch", "st", -36.0, 36.0, 0.0, 0.0, 2 },
                   { "PitchSpread", "Pitch Spread", "ct", 0.0, 1200.0, 6.0, 100.0 },
                   percent ("Octaves", "Octaves", 0.0),
                   percent ("Reverse", "Reverse", 0.0),
                   percent ("Keys", "Keys", 100.0),
                   root,
                   percent ("Level", "Level", 100.0) },
                 {}, true, false, [shelf] { return std::unique_ptr<Module> (new GrainsModule (shelf)); } };
    }

    // Grains, an oscillator below them and noise through the filter. Two
    // voices per note, left and right: each throws its own grains
    inline modular::Rack screeRack (std::shared_ptr<const Shelf> shelf)
    {
        using namespace modular;
        Rack r;
        r.slots.push_back ({ grainsKind (std::move (shelf)), "grains", "Grains", "", "" });
        r.slots.push_back ({ oscKind(), "sub", "Sub", "Sub ", "" });
        r.slots.push_back ({ noiseKind(), "noise", "Noise", "Noise ", "" });
        r.slots.push_back ({ multiKind(), "multi", "Filter", "Filter ", "" });
        r.slots[1].kind.params[1].start = -12.0;
        r.slots[3].kind.params[0].start = 136.0;

        for (std::string n : { "1", "2" })
            r.slots.push_back ({ lfoKind(), "lfo" + n, "LFO " + n, "LFO ", " " + n });

        for (std::string n : { "1", "2" })
            r.slots.push_back ({ envelopeKind(), "env" + n, "Env " + n, "Env ", " " + n });

        r.slots.push_back ({ ampKind(), "amp", "Amp", "Amp ", "" });
        r.slots.back().kind.params[0].start = 20.0;
        r.slots.back().kind.params[3].start = 400.0;
        r.cables = { { "Grains", "Filter" }, { "Sub", "Filter" }, { "Noise", "Filter" }, { "Filter", "Amp" } };
        auto done = std::move (r).finish();
        done.params[Global::unison].spec.start = 2.0;
        done.params[Global::detune].spec.start = 0.0;
        done.params[Global::spread].spec.start = 80.0;
        return done;
    }
}
