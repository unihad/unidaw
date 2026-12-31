#pragma once

// The FM and phase distortion synth "Filigree", without engine or JUCE code:
// a module of the modular synth engine (ModularDsp.h) and its rack.
//
// An operator is a cosine read at a phase that is moved twice: its input and
// its own output push it to and fro (phase modulation, what synths call FM),
// then a map of the period onto itself bends it (phase distortion). At Bend
// 0 the map is straight and a sine is left. The cables between the operators
// are the algorithm.
//
// Nothing filters the result, so two guards keep it from folding back: the
// map gets no steeper and the index no larger than the pitch allows.

#include "ModularDsp.h"

namespace dawd::filigree
{
    using modular::full;

    struct Tuning
    {
        static constexpr double feedback = 0.25;      // of a period, at 100 %
        static constexpr double bendOctaves = 5.5;    // the bent part of the period gets this much shorter
        static constexpr double ringOctaves = 4.5;    // Ring climbs this far
        static constexpr double ringFade = 0.1;       // share of Bend that brings its window in
        static constexpr double steepest = 0.25;      // periods per (oversampled) sample a map may run at
        static constexpr double fastest = 0.35;       // the same with the modulation
        static constexpr double fadeHz = 17000.0, topHz = 20000.0;   // an operator tuned above is silent
        static constexpr double followSeconds = 0.2;   // the index guard lets go
    };

    // cos (2 pi p), off by less than 1e-8
    inline double cosine (double p)
    {
        const double r = p - (double) (long long) (p + (p >= 0.0 ? 0.5 : -0.5));
        const double x = 0.5 - 2.0 * std::abs (r), y = x * x;
        return x * (3.141592640127511 + y * (-5.167710082975331 + y * (2.55007751043289 + y * (-0.5982911901834844 + y * 0.07765744216329551))));
    }

    // sin (pi x) / (pi x)
    inline double sinc (double x) { return std::abs (x) < 1.0e-6 ? 1.0 : std::sin (rung::pi * x) / (rung::pi * x); }

    // Lean: the first half of the period hurries (towards a saw). Block: both
    // halves hurry and wait (square). Spike: the whole period hurries and waits
    // (pulse). Ring: a faster cosine under a window that closes once per period
    // (a formant that climbs)
    enum class Shape { lean, block, spike, ring };

    // The bent cosine, without its offset
    class Map
    {
    public:
        // bend 0 ... 1; step: periods per sample, limits the bend
        void set (Shape s, double bend, double step, int steps, bool jump)
        {
            double goalWarp, goalWindow = 0.0;

            if (s == Shape::ring)
            {
                goalWindow = std::min (1.0, bend / Tuning::ringFade);
                goalWarp = std::exp2 (Tuning::ringOctaves * std::max (0.0, bend - Tuning::ringFade) / (1.0 - Tuning::ringFade));
                goalWarp = std::min (goalWarp, std::max (1.0, Tuning::steepest / step));
                slope = goalWarp;
            }
            else
            {
                const double whole = s == Shape::spike ? 1.0 : 0.5;
                goalWarp = std::max (whole * std::exp2 (-Tuning::bendOctaves * bend), std::min (whole, whole * step / Tuning::steepest));
                slope = whole / goalWarp;
            }

            const double goalOffset = s == Shape::spike ? 1.0 - goalWarp
                                    : s == Shape::ring  ? ringMean (goalWarp, goalWindow)
                                                        : 0.0;

            if (jump || s != shape)
            {
                shape = s;
                warp = goalWarp;
                window = goalWindow;
                offset = goalOffset;
            }

            slideWarp = (goalWarp - warp) / steps;
            slideWindow = (goalWindow - window) / steps;
            slideOffset = (goalOffset - offset) / steps;
        }

        double steepness() const { return slope; }

        // p: 0 ... 1
        double read (double p)
        {
            warp += slideWarp;
            offset += slideOffset;

            switch (shape)
            {
                case Shape::lean:
                    return cosine (p < warp ? 0.5 * p / warp : 0.5 + 0.5 * (p - warp) / (1.0 - warp));

                case Shape::block:
                {
                    const double half = p < 0.5 ? 0.0 : 0.5;
                    return cosine (half + std::min (0.5, 0.5 * (p - half) / warp));
                }

                case Shape::spike:
                    return cosine (std::min (1.0, p / warp)) - offset;

                case Shape::ring:
                    window += slideWindow;
                    return -cosine (warp * (p - 0.5)) * (1.0 - window * (0.5 + 0.5 * cosine (p))) - offset;
            }

            return 0.0;
        }

    private:
        // Mean of Ring over the period; the part without the window has one as
        // well, except at warp 1, where the window opens
        static double ringMean (double warp, double window)
        {
            return -((1.0 - 0.5 * window) * sinc (warp) + 0.25 * window * (sinc (warp - 1.0) + sinc (warp + 1.0)));
        }

        Shape shape = Shape::lean;
        double warp = 0.5, window = 0.0, slideWarp = 0.0, slideWindow = 0.0, slope = 1.0, offset = 0.0, slideOffset = 0.0;
    };

    class OperatorModule : public modular::Module
    {
    public:
        struct Knob { enum { ratio, fine, level, index, shape, bend, feedback, keys, velocity, attack, decay, sustain, release }; };

        void prepare (double, uint32_t seed) override
        {
            random.s = seed;
            spread = random.next();
            slow = drift = 0.0;
        }

        void reset() override { env.kill(); fresh = true; }
        void start (double v) override { velocity = v; env.start(); }
        void stop() override { env.stop(); }

        void control (const double* p, const modular::Context& c) override
        {
            const double seconds = c.steps / c.rate, w = c.wander * c.wander;
            slow += -slow * seconds / 0.3 + random.next() * std::sqrt (seconds) * 5.5;
            drift += (slow - drift) * std::min (1.0, seconds / 0.03);
            const double ratio = p[Knob::ratio] < 0.5 ? 0.5 : p[Knob::ratio];
            const double hz = ratio * rung::midiHz (c.note + p[Knob::fine] + w * (0.25 * spread + 0.012 * drift));
            step = std::min (0.45, hz / c.rate);

            const double e = env.next ({ p[Knob::attack] / 1000.0, p[Knob::decay] / 1000.0, p[Knob::sustain] / 100.0, p[Knob::release] / 1000.0 }, c.rate / c.steps);
            const double keys = std::min (4.0, filter::dbToGain (p[Knob::keys] * (c.note - 60.0) / 12.0));
            const double heard = std::clamp ((Tuning::topHz - hz) / (Tuning::topHz - Tuning::fadeHz), 0.0, 1.0);
            const double goalLevel = full * p[Knob::level] / 100.0 * e * keys * heard * (1.0 - p[Knob::velocity] / 100.0 * (1.0 - velocity * velocity));
            const double goalFeedback = 0.5 * Tuning::feedback * p[Knob::feedback] / 100.0;

            map.set ((Shape) (int) p[Knob::shape], p[Knob::bend] / 100.0, step, c.steps, fresh);

            // The index guard: `push` is how far the input moves the phase in one sample
            index = p[Knob::index] / (2.0 * rung::pi * full);
            release = std::exp (-1.0 / (Tuning::followSeconds * c.rate));
            const double room = std::max (0.0, Tuning::fastest / map.steepness() - step);
            const double goalDepth = index * push > room ? room / push : index;

            if (fresh)
            {
                // all operators start together, at the zero crossing of the sine; the
                // voices of a unison apart
                phase = 0.75 + ratio * 0.31 * c.place;
                phase -= std::floor (phase);
                last = before = lastIn = push = 0.0;
                level = 0.0;
                depth = index;
                feedback = goalFeedback;
            }

            fresh = false;
            slideLevel = (goalLevel - level) / c.steps;
            slideDepth = (goalDepth - depth) / c.steps;
            slideFeedback = (goalFeedback - feedback) / c.steps;
        }

        void process (const double* const* in, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
            {
                level += slideLevel;
                depth += slideDepth;
                feedback += slideFeedback;
                double p = phase + feedback * (last + before);

                if (in[0] != nullptr)
                {
                    const double x = in[0][i];
                    push = std::max (push * release, std::abs (x - lastIn));
                    lastIn = x;
                    p += depth * x;
                }

                p -= std::floor (p);
                before = last;
                last = map.read (p);
                out[i] = level * last;
                phase += step;

                if (phase >= 1.0)
                    phase -= 1.0;
            }
        }

    private:
        Map map;
        rung::Envelope env;
        rung::Random random;
        double spread = 0.0, slow = 0.0, drift = 0.0, velocity = 1.0;
        double phase = 0.0, step = 0.0, last = 0.0, before = 0.0;
        double level = 0.0, index = 0.0, depth = 0.0, feedback = 0.0, slideLevel = 0.0, slideDepth = 0.0, slideFeedback = 0.0;
        double push = 0.0, lastIn = 0.0, release = 0.0;
        bool fresh = true;
    };

    inline modular::Kind operatorKind()
    {
        using namespace modular;
        std::vector<std::string> ratios { "0.5" };   // the others are at their own place in the list

        for (int r = 1; r <= 16; ++r)
            ratios.push_back (std::to_string (r));

        return { "Operator", { choice ("Ratio", "Ratio", ratios, 1), { "Fine", "Fine", "st", -12.0, 12.0, 0.0, 0.0, 2 }, percent ("Level", "Level", 0.0),
                               { "Index", "Index", "rad", 0.0, 16.0, 4.0, 4.0, 2 },
                               choice ("Shape", "Shape", { "Lean", "Block", "Spike", "Ring" }), percent ("Bend", "Bend", 0.0), percent ("Feedback", "Feedback", 0.0),
                               { "Keys", "Keys", "dB/oct", -12.0, 12.0, 0.0 }, percent ("Velocity", "Velocity", 0.0),
                               milliseconds ("Attack", "Attack", 0.5), milliseconds ("Decay", "Decay", 1000.0), percent ("Sustain", "Sustain", 100.0), milliseconds ("Release", "Release", 2000.0) },
                 { "PM" }, true, false, make<OperatorModule>() };
    }

    // Two pairs: 2 into 1 and 4 into 3, the second pair is turned down
    inline modular::Rack filigreeRack()
    {
        using namespace modular;
        Rack r;

        for (std::string n : { "1", "2", "3", "4" })
            r.slots.push_back ({ operatorKind(), "op" + n, "Op " + n, "", " " + n });

        r.slots[0].kind.params[OperatorModule::Knob::level].start = 100.0;
        r.slots[1].kind.params[OperatorModule::Knob::level].start = 30.0;

        for (std::string n : { "1", "2" })
            r.slots.push_back ({ lfoKind(), "lfo" + n, "LFO " + n, "LFO ", " " + n });

        for (std::string n : { "1", "2" })
            r.slots.push_back ({ envelopeKind(), "env" + n, "Env " + n, "Env ", " " + n });

        r.slots.push_back ({ ampKind(), "amp", "Amp", "Amp ", "" });
        r.cables = { { "Op 2", "Op 1 PM" }, { "Op 4", "Op 3 PM" }, { "Op 1", "Amp" }, { "Op 3", "Amp" } };
        r = std::move (r).finish();
        r.params[Global::wander].spec.start = 0.0;   // the ratios stay locked
        return r;
    }
}
