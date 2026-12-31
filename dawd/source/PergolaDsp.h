#pragma once

// The subtractive synth "Pergola", without engine or JUCE code: the analog
// modules (oscillators, high passes, filters, envelopes, LFOs) as modules of
// the modular synth engine (ModularDsp.h), and the rack that holds them all.
//
// Every model is a module of its own. Only what is plugged is computed, so a
// voice costs what its one oscillator and its filters cost.
//
// The modules know their own levels (a full oscillator is 1 high there, on a
// cable `full`) and their own knobs from 0 to 1; the classes here translate.
// A filter has a second input, FM: it moves the cutoff at every sample.

#include "ModularDsp.h"
#include "TrivetDsp.h"
#include "TwineDsp.h"
#include "TallyDsp.h"
#include "YokeDsp.h"
#include "FacetDsp.h"
#include "WeirDsp.h"
#include "SkimDsp.h"
#include "TrestleDsp.h"
#include "TerraceDsp.h"
#include "JunctionDsp.h"
#include "ThistleDsp.h"
#include "FulcrumDsp.h"
#include "TideDsp.h"
#include "GyreDsp.h"

namespace dawd::pergola
{
    using modular::Context;
    using modular::full;

    constexpr double lowCutHz = 14.9;   // takes away the constant part of an uneven wave

    //==========================================================================
    // Oscillators

    // Pitch of up to three oscillators of one voice: an offset of its own each
    // and a slow drift they share, both with Wander (the law of OscModule)
    class Tuner
    {
    public:
        void prepare (rung::Random& random)
        {
            for (auto& s : spread)
                s = random.next();
        }

        void move (rung::Random& random, const Context& c)
        {
            const double seconds = c.steps / c.rate;
            slow += -slow * seconds / 0.3 + random.next() * std::sqrt (seconds) * 5.5;
            drift += (slow - drift) * std::min (1.0, seconds / 0.03);
        }

        // Semitones to add to the pitch of oscillator i
        double offset (size_t i, const Context& c) const { return c.wander * c.wander * (0.25 * spread[i] + 0.012 * drift); }

        // Turns per sample
        double step (size_t i, double pitch, const Context& c) const
        {
            return std::min (0.45, rung::midiHz (c.note + pitch + offset (i, c)) / c.rate);
        }

    private:
        std::array<double, 3> spread {};
        double slow = 0.0, drift = 0.0;
    };

    // What all oscillators share: random numbers, tuning, the low cut
    class Source : public modular::Module
    {
    public:
        void prepare (double rate, uint32_t seed) override
        {
            random.s = seed;
            tuner.prepare (random);
            cut.set (lowCutHz, rate);
            begin (rate);
        }

    protected:
        virtual void begin (double rate) = 0;

        uint32_t seed() { random.next(); return random.s; }
        double phase() { return 0.5 + 0.5 * random.next(); }

        rung::Random random;
        Tuner tuner;
        rung::LowCut cut;
    };

    class TrivetModule : public Source
    {
    public:
        struct Knob { enum { wave1, pitch1, level1, wave2, pitch2, level2, wave3, pitch3, level3, sync, fm, noise, colour }; };

        void control (const double* p, const Context& c) override
        {
            tuner.move (random, c);
            trivet::Settings s;

            for (size_t i = 0; i < 3; ++i)
            {
                const double* q = p + 3 * i;
                s.osc[i].wave = q[0] / 25.0;
                s.osc[i].level = q[2] / 100.0;
                s.osc[i].sync = i > 0 && ((int) p[Knob::sync] & (int) i) != 0;   // Osc 2 is bit 1, Osc 3 bit 2
                step[i] = tuner.step (i, q[1], c);
            }

            s.fm = p[Knob::fm] / 100.0;
            s.noise = p[Knob::noise] / 100.0;
            s.pink = p[Knob::colour] > 0.5;
            trio.set (s, c.steps);
        }

        void process (const double* const*, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
                out[i] = full * trio.next (step);
        }

    private:
        void begin (double rate) override
        {
            trio.prepare (rate, seed());
            const double a = phase(), b = phase();
            trio.setPhases (a, b, phase());
        }

        trivet::Trio trio;
        std::array<double, 3> step {};
    };

    class TwineModule : public Source
    {
    public:
        struct Knob { enum { triangle1, saw1, pulse1, noise, width1, pitch1, sine2, triangle2, saw2, pulse2, width2, pitch2, mix, fm, sync, shape }; };

        void control (const double* p, const Context& c) override
        {
            tuner.move (random, c);
            const auto on = [p] (int k) { return p[k] > 0.5; };
            twine::Settings s;
            s.first = { on (Knob::triangle1), on (Knob::saw1), on (Knob::pulse1), on (Knob::noise), p[Knob::width1] / 100.0 };
            s.second = { on (Knob::sine2), on (Knob::triangle2), on (Knob::saw2), on (Knob::pulse2), p[Knob::width2] / 100.0 };
            s.mix = p[Knob::mix] / 100.0;
            s.fm = p[Knob::fm] / 100.0;
            s.sync = on (Knob::sync);
            s.shape = (twine::Shape) (int) p[Knob::shape];
            pair.set (s, c.steps);
            step1 = tuner.step (0, p[Knob::pitch1], c);
            step2 = tuner.step (1, p[Knob::pitch2], c);
        }

        void process (const double* const*, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
                out[i] = full * cut.process (pair.next (step1, step2));
        }

    private:
        void begin (double rate) override
        {
            pair.prepare (rate, seed());
            const double a = phase();
            pair.setPhases (a, phase());
        }

        twine::Pair pair;
        double step1 = 0.0, step2 = 0.0;
    };

    class TallyModule : public Source
    {
    public:
        struct Knob { enum { ramp, pulse, width, low, lowLevel, noise, pitch }; };

        void control (const double* p, const Context& c) override
        {
            tuner.move (random, c);
            tally::Settings s;
            s.ramp = (tally::Ramp) (int) p[Knob::ramp];
            s.pulse = (tally::Pulse) (int) p[Knob::pulse];
            s.low = (tally::Low) (int) p[Knob::low];
            s.width = p[Knob::width] / 100.0 + c.wander * tally::Tuning::widthSpread * uneven;
            s.lowLevel = p[Knob::lowLevel] / 100.0;
            s.noise = p[Knob::noise] / 100.0;
            osc.set (s, c.steps);
            step = tuner.step (0, p[Knob::pitch] + tally::stretchCents (c.note) / 100.0, c);
        }

        void process (const double* const*, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
                out[i] = full * cut.process (osc.next (step));
        }

    private:
        void begin (double rate) override
        {
            osc.prepare (rate, seed());
            osc.setPhase (4.0 * phase());
            uneven = random.next();
        }

        tally::Oscillator osc;
        double step = 0.0, uneven = 0.0;
    };

    class YokeModule : public Source
    {
    public:
        struct Knob { enum { wave1, width, pitch1, level1, wave2, pitch2, level2 }; };

        void control (const double* p, const Context& c) override
        {
            tuner.move (random, c);
            yoke::Settings s;
            s.first = (yoke::First) (int) p[Knob::wave1];
            s.second = (yoke::Second) (int) p[Knob::wave2];
            s.width = p[Knob::width] / 100.0;
            s.level1 = p[Knob::level1] / 100.0;
            s.level2 = p[Knob::level2] / 100.0;
            pair.set (s, c.steps);
            step1 = tuner.step (0, p[Knob::pitch1], c);
            step2 = tuner.step (1, p[Knob::pitch2], c);
        }

        void process (const double* const*, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
                out[i] = full * cut.process (pair.next (step1, step2));
        }

    private:
        void begin (double rate) override
        {
            pair.prepare (rate, seed());
            const double a = phase();
            pair.setPhases (a, phase());
        }

        yoke::Pair pair;
        double step1 = 0.0, step2 = 0.0;
    };

    class FacetModule : public Source
    {
    public:
        struct Knob { enum { shape1, form1, twist1, pitch1, shape2, form2, twist2, pitch2, mix, fm, sync, ring, clean }; };

        void reset() override { pair.reset(); }

        void control (const double* p, const Context& c) override
        {
            tuner.move (random, c);
            facet::Settings s;

            for (size_t i = 0; i < 2; ++i)
            {
                const double* q = p + 4 * i;
                s.osc[i] = { (facet::Shape) (int) q[0], q[1] / 100.0, q[2] / 100.0, q[3] + tuner.offset (i, c) };
            }

            s.mix = p[Knob::mix] / 100.0;
            s.fm = p[Knob::fm];
            s.sync = p[Knob::sync] > 0.5;
            s.ring = p[Knob::ring] > 0.5;
            s.clean = p[Knob::clean] > 0.5;
            pair.control (s, rung::midiHz (c.note), c.steps);
        }

        void process (const double* const*, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
                out[i] = full * cut.process (pair.next());
        }

    private:
        void begin (double rate) override { pair.prepare (rate, seed()); }

        facet::Pair pair;
    };

    //==========================================================================
    // Filters

    inline double heard (const double* const* in, int i) { return in[0] == nullptr ? 0.0 : in[0][i] / full; }

    inline double cutoffHz (double note, double keys, const Context& c) { return rung::midiHz (note + keys / 100.0 * (c.note - 60.0)); }

    // Semitones the FM input moves the cutoff by. The knob is the way from the
    // lowest to the highest point of a full oscillator
    class Fm
    {
    public:
        void set (double semitones, int steps, bool jump)
        {
            const double goal = 0.5 * semitones / full;

            if (jump)
                depth = goal;

            slide = (goal - depth) / steps;
        }

        double bend (const double* const* in, int i)
        {
            depth += slide;
            return in[1] == nullptr ? 0.0 : std::clamp (depth * in[1][i], -120.0, 120.0);
        }

    private:
        double depth = 0.0, slide = 0.0;
    };

    class WeirModule : public modular::Module
    {
    public:
        void prepare (double rate, uint32_t) override { filter.prepare (rate); }
        void reset() override { filter.reset(); }
        void control (const double* p, const Context& c) override { filter.set (rung::midiHz (p[0]), c.steps); }

        void process (const double* const* in, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
                out[i] = full * filter.process (heard (in, i));
        }

    private:
        weir::Sweep filter;
    };

    class StepModule : public modular::Module
    {
    public:
        void prepare (double rate, uint32_t) override { filter.prepare (rate); }
        void reset() override { filter.reset(); }
        void control (const double* p, const Context& c) override { filter.set ((weir::Position) (int) p[0], c.steps); }

        void process (const double* const* in, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
                out[i] = full * filter.process (heard (in, i));
        }

    private:
        weir::Step filter;
    };

    class SkimModule : public modular::Module
    {
    public:
        struct Knob { enum { character, cutoff, peak, keys }; };

        void prepare (double rate, uint32_t seed) override { filter.prepare (rate, seed); }
        void reset() override { filter.reset(); }

        void control (const double* p, const Context& c) override
        {
            filter.set ((skim::Character) (int) p[Knob::character], cutoffHz (p[Knob::cutoff], p[Knob::keys], c), p[Knob::peak] / 100.0, c.steps);
        }

        void process (const double* const* in, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
                out[i] = full * filter.process (heard (in, i));
        }

    private:
        skim::HighPass filter;
    };

    // The three filters with the same calls: a switch, Cutoff, Peak, Keys, FM, Return
    struct FilterKnob { enum { type, cutoff, peak, keys, fm, back }; };

    // Two of the filters come out much quieter than they are fed. `level` brings
    // them to about the level of the oscillators: the ladder a little above, as
    // Peak takes much of it away, the biting one, which keeps it, a little below
    template <typename Filter, typename Type, void (Filter::*setType) (Type), double level = 1.0>
    class FilterModule : public modular::Module
    {
    public:
        void prepare (double rate, uint32_t seed) override { filter.prepare (rate, seed); }
        void reset() override { filter.reset(); fresh = true; }

        void control (const double* p, const Context& c) override
        {
            using K = FilterKnob;

            if (const auto t = (Type) (int) p[K::type]; fresh || t != type)
                (filter.*setType) (type = t);

            filter.control (cutoffHz (p[K::cutoff], p[K::keys], c), p[K::peak] / 100.0, p[K::back] / 100.0, c.steps);
            fm.set (p[K::fm], c.steps, fresh);
            fresh = false;
        }

        void process (const double* const* in, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
                out[i] = level * full * filter.process (heard (in, i), fm.bend (in, i));
        }

    private:
        Filter filter;
        Fm fm;
        Type type {};
        bool fresh = true;
    };

    using TrestleModule = FilterModule<trestle::Filter, trestle::Slope, &trestle::Filter::setSlope, 6.0>;
    using JunctionModule = FilterModule<junction::Filter, junction::Kind, &junction::Filter::setKind>;
    using ThistleModule = FilterModule<thistle::Filter, thistle::Character, &thistle::Filter::setCharacter, 4.5>;

    class TerraceModule : public modular::Module
    {
    public:
        struct Knob { enum { slope, tone, cutoff, peak, keys, fm }; };

        void prepare (double newRate, uint32_t seed) override { rate = newRate; random.s = seed; }
        void reset() override { filter.reset(); fresh = true; }

        void control (const double* p, const Context& c) override
        {
            slope = (terrace::Slope) (int) p[Knob::slope];
            tone = (terrace::Tone) (int) p[Knob::tone];
            const double goalHz = cutoffHz (p[Knob::cutoff], p[Knob::keys], c);
            goal = terrace::LowPass::coefs (tone, goalHz, p[Knob::peak] / 100.0, rate);

            if (fresh)
            {
                now = goal;
                hz = goalHz;
            }

            left = c.steps;
            slideHz = (goalHz - hz) / c.steps;
            fm.set (p[Knob::fm], c.steps, fresh);
            fresh = false;
        }

        void process (const double* const* in, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
            {
                hz += slideHz;
                now.slide (goal, 1.0 / std::max (1, left--));
                auto c = now;

                if (const double bend = fm.bend (in, i); bend != 0.0)
                    c.g = terrace::LowPass::stage (tone, hz * std::exp2 (bend / 12.0), rate);

                // a breath of noise to start singing from
                out[i] = full * filter.process (heard (in, i) + 1.0e-5 * random.next(), c, slope, tone);
            }
        }

    private:
        terrace::LowPass filter;
        terrace::LowPass::Coefs now, goal;
        terrace::Slope slope = terrace::Slope::db24;
        terrace::Tone tone = terrace::Tone::lively;
        rung::Random random;
        Fm fm;
        double rate = 88200.0, hz = 1000.0, slideHz = 0.0;
        int left = 0;
        bool fresh = true;
    };

    class FulcrumModule : public modular::Module
    {
    public:
        struct Knob { enum { middle, cutoff, peak, tilt, keys, fm, back }; };

        void prepare (double rate, uint32_t) override { filter.prepare (rate); }
        void reset() override { filter.reset(); fresh = true; }

        void control (const double* p, const Context& c) override
        {
            filter.setMiddle ((fulcrum::Middle) (int) p[Knob::middle]);
            filter.control (cutoffHz (p[Knob::cutoff], p[Knob::keys], c), p[Knob::peak] / 100.0, p[Knob::tilt] / 100.0, p[Knob::back] / 100.0, c.steps);
            fm.set (p[Knob::fm], c.steps, fresh);
            fresh = false;
        }

        void process (const double* const* in, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
                out[i] = full * filter.process (heard (in, i), fm.bend (in, i));
        }

    private:
        fulcrum::Filter filter;
        Fm fm;
        bool fresh = true;
    };

    //==========================================================================
    // Envelopes and LFOs

    // tide::Envelope with its times in ms: the attack until it is full, decay
    // and release until 40 dB below. Unlike there, overshoot has a release too
    class Times
    {
    public:
        struct Knob { enum { kind, attack, decay, sustain, release, velocity, keys }; };

        void reset() { env.reset(); waiting = released = false; }
        void start (double v) { velocity = v; waiting = true; released = false; }   // it needs the note, so control() does it
        void stop() { released = true; if (! waiting) env.stop(); }
        bool active() const { return waiting || env.active(); }

        double next (const double* p, const Context& c, tide::Use use)
        {
            using T = tide::Tuning;
            tide::Settings s;
            s.kind = (tide::Kind) (int) p[Knob::kind];
            s.use = use;
            const bool charge = s.kind == tide::Kind::charge, ramp = s.kind == tide::Kind::ramp, loud = use == tide::Use::level;
            const auto& up = charge ? T::chargeAttack : ramp ? T::rampAttack : T::overshootAttack;
            const auto& down = charge ? T::chargeDecay : ramp ? T::rampDecay : loud ? T::levelDecay : T::overshootDecay;
            static const double curve = std::log (T::chargeTarget / (T::chargeTarget - 1.0));   // time constants until charge is full
            s.attack = knob (up, (charge ? curve : loud && ! ramp ? early : 1.0) * 1000.0 / p[Knob::attack]);
            const double fall = charge ? 3.77 : ramp ? 2.72 : loud ? 3.94 : 3.86;   // time constants for 40 dB: the curves aim below 0
            s.decay = knob (down, fall * 1000.0 / p[(int) (released && ! charge && ! ramp ? Knob::release : Knob::decay)]);
            s.release = knob (down, fall * 1000.0 / p[Knob::release]);
            s.sustain = p[Knob::sustain] / 100.0;
            s.velocity = p[Knob::velocity] / 100.0;
            s.keyFollow = p[Knob::keys] / 100.0;

            if (waiting)
            {
                waiting = false;
                env.start (c.key, velocity);

                if (released)
                    env.stop();
            }

            return env.next (s, c.steps / c.rate);
        }

    private:
        static constexpr double early = 0.56;   // overshoot as a level is full before its attack ends

        // The knob with this rate (per second); the law goes on beyond its ends
        static double knob (const tide::Tuning::Law& law, double rate) { return (law.top - std::log (std::max (1.0e-3, rate - law.leak))) / law.slope; }

        tide::Envelope env;
        double velocity = 1.0;
        bool waiting = false, released = false;
    };

    class TideModule : public modular::Module
    {
    public:
        void reset() override { env.reset(); level = 0.0; }
        void start (double v) override { env.start (v); }
        void stop() override { env.stop(); }
        double value() const override { return level; }
        void control (const double* p, const Context& c) override { level = env.next (p, c, tide::Use::modulation); }

    private:
        Times env;
        double level = 0.0;
    };

    // Last module of the rack
    class TideAmpModule : public modular::Module
    {
    public:
        static constexpr int gainKnob = Times::Knob::keys + 1;

        void reset() override
        {
            env.reset();
            level = goal = 0.0;
            fresh = true;
        }

        void start (double v) override { env.start (v); }
        void stop() override { env.stop(); }
        bool active() const override { return env.active() || goal > 0.0; }   // plays the last bit out

        void control (const double* p, const Context& c) override
        {
            level = goal;
            goal = env.active() ? env.next (p, c, tide::Use::level) : 0.0;
            slide = (goal - level) / c.steps;

            const double goalGain = p[gainKnob] / 100.0;

            if (fresh)
                gain = goalGain;

            fresh = false;
            slideGain = (goalGain - gain) / c.steps;
        }

        void process (const double* const* in, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
            {
                level += slide;
                gain += slideGain;
                out[i] = in[0] == nullptr ? 0.0 : in[0][i] * gain * level;
            }
        }

    private:
        Times env;
        double level = 0.0, goal = 0.0, slide = 0.0, gain = 1.0, slideGain = 0.0;
        bool fresh = true;
    };

    class GyreModule : public modular::Module
    {
    public:
        struct Knob { enum { wave, rate, fade, phase, restart, range, sync }; };

        void prepare (double, uint32_t seed) override { lfo.prepare (seed); }
        void start (double) override { waiting = true; }
        double value() const override { return level; }

        void control (const double* p, const Context& c) override
        {
            gyre::Settings s;
            s.wave = (gyre::Wave) (int) p[Knob::wave];
            s.hertz = p[Knob::rate];
            s.fade = std::cbrt (p[Knob::fade] / 1000.0) / gyre::Tuning::fadeScale;
            s.phase = p[Knob::phase] / 360.0;
            s.restart = p[Knob::restart] > 0.5 ? gyre::Restart::chance : gyre::Restart::note;
            s.positive = p[Knob::range] > 0.5;

            if (waiting)
                lfo.start (s, 0.0, true);

            waiting = false;
            const double length = modular::quartersOf (p[Knob::sync]);   // a note value: the song says where it is, not Restart
            level = length > 0.0 ? lfo.at (s, c.quarters / length, c.steps / c.rate, (uint32_t) c.slot) : lfo.next (s, c.steps / c.rate);
        }

    private:
        gyre::Lfo lfo;
        double level = 0.0;
        bool waiting = false;
    };

    //==========================================================================
    // Kinds

    using modular::Kind;
    using modular::ParamSpec;
    using modular::choice;
    using modular::percent;

    inline ParamSpec onOff (std::string id, std::string name, bool on = false) { return choice (id, name, { "Off", "On" }, on ? 1 : 0); }
    inline ParamSpec pitch (std::string id, std::string name) { return { id, name, "st", -36.0, 36.0, 0.0, 0.0, 2 }; }
    inline ParamSpec attack (double start) { return { "Attack", "Attack", "ms", 0.5, 4000.0, start, 100.0 }; }
    inline ParamSpec fall (std::string id, double start) { return { id, id, "ms", 0.5, 20000.0, start, 400.0 }; }

    inline Kind trivetKind()
    {
        Kind k { "Three oscillators", {}, {}, true, false, modular::make<TrivetModule>() };

        for (std::string n : { "1", "2", "3" })
        {
            k.params.push_back (percent ("Wave" + n, "Wave " + n, 50.0));
            k.params.push_back (pitch ("Pitch" + n, "Pitch " + n));
            k.params.push_back (percent ("Level" + n, "Level " + n, n == "1" ? 100.0 : 0.0));
        }

        k.params.push_back (choice ("Sync", "Sync", { "Off", "Osc 2", "Osc 3", "Both" }));
        k.params.push_back (percent ("Fm", "FM", 0.0));
        k.params.push_back (percent ("Noise", "Noise", 0.0));
        k.params.push_back (choice ("Colour", "Colour", { "White", "Pink" }));
        return k;
    }

    inline Kind twineKind()
    {
        return { "Oscillator pair", { onOff ("Triangle1", "Triangle 1"), onOff ("Saw1", "Saw 1", true), onOff ("Pulse1", "Pulse 1"), onOff ("Noise", "Noise"), percent ("Width1", "Width 1", 50.0), pitch ("Pitch1", "Pitch 1"),
                                      onOff ("Sine2", "Sine 2"), onOff ("Triangle2", "Triangle 2"), onOff ("Saw2", "Saw 2"), onOff ("Pulse2", "Pulse 2", true), percent ("Width2", "Width 2", 50.0), pitch ("Pitch2", "Pitch 2"),
                                      percent ("Mix", "Mix", 50.0), percent ("Fm", "FM", 0.0), onOff ("Sync", "Sync"), choice ("Shape", "Shape", { "Straight", "Warm", "Chipped" }) },
                 {}, true, false, modular::make<TwineModule>() };
    }

    inline Kind tallyKind()
    {
        return { "Counter oscillator", { choice ("Ramp", "Ramp", { "Off", "Plain", "Halves", "Width", "Teeth", "Pairs" }, 1), choice ("Pulse", "Pulse", { "Off", "Half", "Quarter", "Width" }), percent ("Width", "Width", 50.0),
                                         choice ("Low", "Low", { "Square", "Quarter", "Two Bursts", "Four Bursts", "Deep Square", "Deep Quarter" }), percent ("LowLevel", "Low Level", 50.0), percent ("Noise", "Noise", 0.0), pitch ("Pitch", "Pitch") },
                 {}, true, false, modular::make<TallyModule>() };
    }

    inline Kind yokeKind()
    {
        return { "Oscillator pair", { choice ("Wave1", "Wave 1", { "Triangle", "Saw", "Pulse", "Noise" }, 1), percent ("Width", "Width", 0.0), pitch ("Pitch1", "Pitch 1"), percent ("Level1", "Level 1", 50.0),
                                      choice ("Wave2", "Wave 2", { "Saw", "Square", "Thin Pulse", "Cross" }), pitch ("Pitch2", "Pitch 2"), percent ("Level2", "Level 2", 0.0) },
                 {}, true, false, modular::make<YokeModule>() };
    }

    inline Kind facetKind()
    {
        const std::vector<std::string> shapes { "Swarm", "Wrap", "Noise", "Echo", "Pulse", "Ramp", "Triangle" };
        return { "Digital oscillators", { choice ("Shape1", "Shape 1", shapes, 0), percent ("Form1", "Form 1", 50.0), percent ("Twist1", "Twist 1", 50.0), pitch ("Pitch1", "Pitch 1"),
                                          choice ("Shape2", "Shape 2", shapes, 5), percent ("Form2", "Form 2", 50.0), percent ("Twist2", "Twist 2", 0.0), pitch ("Pitch2", "Pitch 2"),
                                          percent ("Mix", "Mix", 0.0), { "Fm", "FM", "oct", 0.0, 4.0, 0.0, 0.0, 2 }, onOff ("Sync", "Sync"), onOff ("Ring", "Ring"), onOff ("Clean", "Clean", true) },
                 {}, true, false, modular::make<FacetModule>() };
    }

    inline Kind weirKind() { return { "High pass", { modular::cutoff (16.0) }, { "" }, true, false, modular::make<WeirModule>() }; }
    inline Kind stepKind() { return { "Bass switch", { choice ("Position", "Position", { "Lift", "Open", "Low", "Mid", "High" }, 1) }, { "" }, true, false, modular::make<StepModule>() }; }

    inline Kind skimKind()
    {
        return { "High pass with resonance", { choice ("Character", "Character", { "Rough", "Lean" }), modular::cutoff (40.0), percent ("Peak", "Peak", 0.0), percent ("Keys", "Keys", 0.0) }, { "" }, true, false, modular::make<SkimModule>() };
    }

    // Cutoff, Peak and Keys, then what stands between, FM and Return
    inline std::vector<ParamSpec> filterKnobs (std::vector<ParamSpec> front, std::vector<ParamSpec> middle = {}, bool withReturn = true)
    {
        front.push_back (modular::cutoff (96.0));
        front.push_back (percent ("Peak", "Peak", 0.0));

        for (auto& m : middle)
            front.push_back (m);

        front.push_back (percent ("Keys", "Keys", 0.0));
        front.push_back ({ "Fm", "FM", "st", 0.0, 96.0, 0.0, 24.0 });

        if (withReturn)
            front.push_back (percent ("Return", "Return", 0.0));

        return front;
    }

    inline Kind trestleKind() { return { "Ladder low pass", filterKnobs ({ choice ("Slope", "Slope", { "24 dB", "12 dB" }) }), { "", "FM" }, true, false, modular::make<TrestleModule>() }; }
    inline Kind terraceKind() { return { "Clean low pass", filterKnobs ({ choice ("Slope", "Slope", { "24 dB", "12 dB" }), choice ("Tone", "Tone", { "Lively", "Calm" }) }, {}, false), { "", "FM" }, true, false, modular::make<TerraceModule>() }; }
    inline Kind junctionKind() { return { "Four-way filter", filterKnobs ({ choice ("Kind", "Kind", { "Low 24 dB", "Low 12 dB", "High", "Band" }) }), { "", "FM" }, true, false, modular::make<JunctionModule>() }; }
    inline Kind thistleKind() { return { "Biting low pass", filterKnobs ({ choice ("Character", "Character", { "Burr", "Sting" }) }), { "", "FM" }, true, false, modular::make<ThistleModule>() }; }
    inline Kind fulcrumKind() { return { "Tilting filter", filterKnobs ({ choice ("Middle", "Middle", { "Gap", "Band" }) }, { percent ("Tilt", "Tilt", 0.0) }), { "", "FM" }, true, false, modular::make<FulcrumModule>() }; }

    inline std::vector<ParamSpec> envelopeKnobs (double sustain, double velocity)
    {
        return { choice ("Kind", "Kind", { "Overshoot", "Charge", "Ramp" }, 1), attack (2.0), fall ("Decay", 400.0), percent ("Sustain", "Sustain", sustain), fall ("Release", 150.0),
                 percent ("Velocity", "Velocity", velocity), percent ("Keys", "Keys", 0.0) };
    }

    inline Kind tideKind() { return { "Envelope", envelopeKnobs (0.0, 0.0), {}, false, true, modular::make<TideModule>() }; }

    inline Kind ampKind()
    {
        Kind k { "Amp", envelopeKnobs (80.0, 50.0), { "" }, false, false, modular::make<TideAmpModule>() };
        k.params.push_back (percent ("Level", "Level", 100.0));
        return k;
    }

    inline Kind gyreKind()
    {
        return { "LFO", { choice ("Wave", "Wave", { "Sine", "Triangle", "Saw Up", "Saw Down", "Square", "Square Low", "Random Steps", "Random Glide" }), { "Rate", "Rate", "Hz", 0.02, 50.0, 5.0, 4.0, 2 },
                          { "Fade", "Fade", "ms", 0.0, 10000.0, 0.0, 1000.0 }, { "Phase", "Phase", "deg", 0.0, 360.0, 0.0, 0.0, 0 },
                          choice ("Restart", "Restart", { "Note", "Anywhere" }), choice ("Range", "Range", { "Both Ways", "Up" }), modular::syncChoice() },
                 {}, false, true, modular::make<GyreModule>() };
    }

    // One of everything. Out of the box: oscillators, high pass, low pass,
    // bass switch; the others wait to be plugged or swapped in
    inline modular::Rack pergolaRack()
    {
        modular::Rack r;
        const auto add = [&r] (Kind k, std::string id, std::string name) { r.slots.push_back ({ std::move (k), id, name, name + " ", "" }); };
        add (trivetKind(), "trivet", "Trivet");
        add (twineKind(), "twine", "Twine");
        add (tallyKind(), "tally", "Tally");
        add (yokeKind(), "yoke", "Yoke");
        add (facetKind(), "facet", "Facet");
        add (weirKind(), "weir", "Weir");
        add (skimKind(), "skim", "Skim");
        add (trestleKind(), "trestle", "Trestle");
        add (terraceKind(), "terrace", "Terrace");
        add (junctionKind(), "junction", "Junction");
        add (thistleKind(), "thistle", "Thistle");
        add (fulcrumKind(), "fulcrum", "Fulcrum");
        add (stepKind(), "step", "Step");

        for (std::string n : { "1", "2" })
            r.slots.push_back ({ gyreKind(), "lfo" + n, "LFO " + n, "LFO ", " " + n });

        for (std::string n : { "1", "2" })
            r.slots.push_back ({ tideKind(), "env" + n, "Env " + n, "Env ", " " + n });

        add (ampKind(), "amp", "Amp");
        r.cables = { { "Trivet", "Weir" }, { "Weir", "Trestle" }, { "Trestle", "Step" }, { "Step", "Amp" } };
        r.folds = true;
        return std::move (r).finish();
    }
}
