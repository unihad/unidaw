#pragma once

// "Clatter", a drum synth on the modular engine (ModularDsp.h), without engine
// or JUCE code. One rack holds a whole kit: nine drums, each a module of its
// own, and Rack::pads says which key plays which. A voice computes only the
// drum it plays. Every hit is a one-shot: the envelopes of the drum end it,
// not the key.
//
// Three kinds of drums:
//   strike  a sine whose pitch falls onto Tune, a triangle above it (Overtone)
//           and a burst of noise through a band: kick, snare, rim, toms
//   clap    noise through a band, three short bursts and a tail
//   metal   square waves that do not fit each other, or noise, through a high
//           pass (hats, cymbal) or a band (bell)
//
// All times are until 40 dB below.

#include "JunctionDsp.h"
#include "ModularDsp.h"
#include "TwineDsp.h"
#include "YokeDsp.h"

namespace dawd::modular::clatter
{
    struct Tuning
    {
        static constexpr double wanderPitch = 0.3, wanderLevel = 0.15;   // of a hit at full Wander: semitones, share
        static constexpr double bandNoise = 520.0;    // noise in a band: times 1 / sqrt (Hz), so it is as loud at any tone
        static constexpr double highNoise = 4.5;      // noise above the corner of a high pass
        static constexpr double clapPeak = 0.45, bellPeak = 0.35;
        static constexpr double squares = 13.0;       // six squares behind the high pass
        static constexpr double bell = 2.8;
        static constexpr double drive = 9.0;          // of Out at full Drive
        static constexpr double outGain = 2.0;
        // pitches of the squares against the first
        static constexpr std::array<double, 6> ratios { 1.0, 1.37, 1.79, 2.23, 2.81, 3.43 };
        static constexpr double bellRatio = 1.49;
        static constexpr int tomKey = 45;             // plays Tom Tune; its neighbours follow the keyboard
    };

    inline double midiNote (double hz) { return 69.0 + 12.0 * std::log2 (hz / 440.0); }

    // Falls from 1, never rises
    struct Fall
    {
        double level = 0.0, factor = 0.0;

        void hit() { level = 1.0; }
        void set (double ms, double rate) { factor = std::exp (-4.605 / (ms / 1000.0 * rate)); }
        bool active() const { return level > 1.0e-5; }

        double next()
        {
            const double now = level;
            level *= factor;
            return now;
        }
    };

    // Slides to its goal within a block; the first one of a hit counts at once
    struct Slide
    {
        double now = 0.0, by = 0.0;

        void set (double goal, int steps, bool atOnce)
        {
            if (atOnce)
                now = goal;

            by = (goal - now) / steps;
        }

        double next() { return now += by; }
    };

    class DrumModule : public Module
    {
    public:
        void prepare (double r, uint32_t s) override
        {
            rate = r;
            random.s = s;
        }

        void key (int k) override { played = k; }
        double pan() const override { return place; }

    protected:
        // A new hit draws how far it is off
        void begin()
        {
            fresh = true;
            offPitch = random.next();
            offLevel = random.next();
        }

        // Semitones on top of the knob: Tune, bend and Wander
        double shift (const Context& c) const { return c.note - played + Tuning::wanderPitch * c.wander * offPitch; }

        void setLevel (double percent, double newPlace, const Context& c)
        {
            level.set (full * percent / 100.0 * (1.0 + Tuning::wanderLevel * c.wander * offLevel), c.steps, fresh);
            place = newPlace / 100.0;
        }

        rung::Random random;
        Slide level;
        double rate = 88200.0;
        bool fresh = true;

        int played = 60;

    private:
        double offPitch = 0.0, offLevel = 0.0, place = 0.0;
    };

    //==========================================================================
    class StrikeModule : public DrumModule
    {
    public:
        // overtone: pitch of the triangle against the sine. follows: plays its key
        StrikeModule (double overtone, bool follows) : ratio (overtone), keyed (follows) {}

        void prepare (double r, uint32_t s) override
        {
            DrumModule::prepare (r, s);
            band.prepare (r, s);
            band.setKind (junction::Kind::band);
        }

        void reset() override { body.level = noise.level = 0.0; }

        void start (double) override
        {
            begin();
            band.reset();
            pair.prepare (rate, 1);
            pair.setPhases (0.25, 0.5);   // both waves cross zero upwards
            body.hit();
            noise.hit();
            age = 0.0;
        }

        bool active() const override { return body.active() || (noise.active() && noisy); }

        void control (const double* p, const Context& c) override
        {
            const double tune = p[0] + shift (c) + (keyed ? played - Tuning::tomKey : 0);
            const auto stepAt = [&] (double t) { return std::min (0.2, rung::midiHz (tune + p[1] * std::exp (-4605.0 * t / p[2])) / c.rate); };

            if (fresh)
                step.now = stepAt (0.0);

            age += c.steps / c.rate;
            step.set (stepAt (age), c.steps, false);

            twine::Settings s;
            s.first.saw = s.second.saw = false;
            s.first.triangle = s.second.sine = true;
            s.mix = 1.0 - p[3] / 100.0;
            pair.set (s, c.steps);
            body.set (p[4], c.rate);

            const double hz = rung::midiHz (p[6]);
            noisy = p[5] > 0.0;
            amount.set (p[5] / 100.0 * Tuning::bandNoise / std::sqrt (hz), c.steps, fresh);
            band.control (hz, 0.0, 0.0, c.steps);
            noise.set (p[7], c.rate);
            setLevel (p[8], p[9], c);
            fresh = false;
        }

        void process (const double* const*, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
            {
                const double s = step.next(), a = amount.next();
                double y = pair.next (s * ratio, s) / twine::Tuning::level * body.next();

                if (noisy)
                    y += band.process (a * noise.next() * random.next());

                out[i] = level.next() * y;
            }
        }

    private:
        const double ratio;
        const bool keyed;
        twine::Pair pair;
        junction::Filter band;
        Fall body, noise;
        Slide step, amount;
        double age = 0.0;
        bool noisy = true;
    };

    class ClapModule : public DrumModule
    {
    public:
        void prepare (double r, uint32_t s) override
        {
            DrumModule::prepare (r, s);
            band.prepare (r, s);
            band.setKind (junction::Kind::band);
        }

        void reset() override { burst.level = 0.0; }

        void start (double) override
        {
            begin();
            band.reset();
            burst.hit();
            bursts = 3;
            since = 0;
        }

        bool active() const override { return bursts > 0 || burst.active(); }

        void control (const double* p, const Context& c) override
        {
            const double hz = rung::midiHz (p[0] + shift (c));
            band.control (hz, Tuning::clapPeak, 0.0, c.steps);
            amount.set (Tuning::bandNoise / std::sqrt (hz), c.steps, fresh);
            apart = std::max (1, (int) (p[1] / 1000.0 * c.rate));
            quick.set (p[1], c.rate);
            tail.set (p[2], c.rate);
            setLevel (p[3], p[4], c);
            fresh = false;
        }

        void process (const double* const*, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
            {
                if (bursts > 0 && ++since > apart)
                {
                    since = 0;
                    --bursts;
                    burst.hit();
                }

                burst.factor = bursts > 0 ? quick.factor : tail.factor;
                out[i] = level.next() * band.process (amount.next() * burst.next() * random.next());
            }
        }

    private:
        junction::Filter band;
        Fall burst, quick, tail;   // the last two only carry their speed
        Slide amount;
        int bursts = 0, since = 0, apart = 1;
    };

    class MetalModule : public DrumModule
    {
    public:
        explicit MetalModule (bool isBell) : bell (isBell) {}

        void prepare (double r, uint32_t s) override
        {
            DrumModule::prepare (r, s);
            filter.prepare (r, s);
            filter.setKind (bell ? junction::Kind::band : junction::Kind::high);

            for (auto& q : squares)
                q.prepare (r, 1);
        }

        void reset() override { fall.level = 0.0; }

        void start (double) override
        {
            begin();
            filter.reset();
            fall.hit();

            for (auto& q : squares)
                q.setPhases (0.5 + 0.5 * random.next(), 0.5 + 0.5 * random.next());
        }

        bool active() const override { return fall.active(); }

        void control (const double* p, const Context& c) override
        {
            const double base = rung::midiHz (p[0] + shift (c)) / c.rate, hz = rung::midiHz (p[2]);

            for (size_t i = 0; i < steps.size(); ++i)
                steps[i] = std::min (0.2, base * (bell ? (i == 0 ? 1.0 : Tuning::bellRatio) : Tuning::ratios[i]));

            yoke::Settings s;
            s.first = yoke::First::pulse;
            s.second = yoke::Second::square;
            s.level1 = s.level2 = 1.0;

            for (auto& q : squares)
                q.set (s, c.steps);

            const double share = p[1] / 100.0;
            metal.set ((1.0 - share) * (bell ? Tuning::bell : Tuning::squares / 3.0) / (2.0 * yoke::Tuning::level), c.steps, fresh);
            hiss.set (share * (bell ? Tuning::bandNoise / std::sqrt (hz) : Tuning::highNoise), c.steps, fresh);
            filter.control (hz, bell ? Tuning::bellPeak : 0.0, 0.0, c.steps);
            fall.set (p[3], c.rate);
            setLevel (p[4], p[5], c);
            fresh = false;
        }

        void process (const double* const*, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
            {
                double x = 0.0;

                for (size_t q = 0; q < (bell ? 1u : squares.size()); ++q)
                    x += squares[q].next (steps[2 * q], steps[2 * q + 1]);

                x = metal.next() * x + hiss.next() * random.next();
                out[i] = level.next() * filter.process (x) * fall.next();
            }
        }

    private:
        const bool bell;
        std::array<yoke::Pair, 3> squares;
        std::array<double, 6> steps {};
        junction::Filter filter;
        Fall fall;
        Slide metal, hiss;
    };

    // Last module: velocity and a soft limit
    class OutModule : public Module
    {
    public:
        void reset() override { fresh = true; }

        void start (double v) override
        {
            velocity = v;
            fresh = true;
        }

        void control (const double* p, const Context& c) override
        {
            const double d = p[0] / 100.0;
            drive = Tuning::drive * d * d;
            gain.set (1.0 - p[1] / 100.0 * (1.0 - velocity * velocity), c.steps, fresh);
            fresh = false;
        }

        void process (const double* const* in, double* out, int n) override
        {
            // a full sound stays as loud, what is below comes up
            const double top = drive > 0.01 ? full / rung::limit (drive) : 0.0;

            for (int i = 0; i < n; ++i)
            {
                const double x = in[0] == nullptr ? 0.0 : gain.next() * in[0][i];
                out[i] = Tuning::outGain * (top > 0.0 ? top * rung::limit (drive * x / full) : x);
            }
        }

    private:
        Slide gain;
        double velocity = 1.0, drive = 0.0;
        bool fresh = true;
    };

    //==========================================================================
    inline ParamSpec pitch (std::string id, std::string name, double low, double high, double hz)
    {
        ParamSpec p { id, name, "Hz", low, high, midiNote (hz) };
        p.isNote = true;
        return p;
    }

    inline ParamSpec time (std::string id, std::string name, double low, double high, double middle, double start) { return { id, name, "ms", low, high, start, middle }; }
    inline ParamSpec tone (std::string id, std::string name, double hz) { return pitch (id, name, 60.0, 128.0, hz); }
    inline ParamSpec pan (double start) { return { "Pan", "Pan", "%", -100.0, 100.0, start }; }

    struct Strike { double tune, sweep, sweepTime, overtone, decay, noise, noiseTone, noiseDecay, level, pan; };

    inline Kind strikeKind (const Strike& s, double ratio, bool follows = false)
    {
        return { "Strike", { pitch ("Tune", "Tune", 20.0, 92.0, s.tune), { "Sweep", "Sweep", "st", 0.0, 60.0, s.sweep }, time ("SweepTime", "Sweep Time", 2.0, 1000.0, 80.0, s.sweepTime),
                             percent ("Overtone", "Overtone", s.overtone), time ("Decay", "Decay", 10.0, 5000.0, 300.0, s.decay),
                             percent ("Noise", "Noise", s.noise), tone ("NoiseTone", "Noise Tone", s.noiseTone), time ("NoiseDecay", "Noise Decay", 2.0, 3000.0, 150.0, s.noiseDecay),
                             percent ("Level", "Level", s.level), pan (s.pan) },
                 {}, true, false, [=] { return std::unique_ptr<Module> (new StrikeModule (ratio, follows)); } };
    }

    inline Kind clapKind (double hz, double spread, double decay, double level, double place)
    {
        return { "Clap", { tone ("Tone", "Tone", hz), time ("Spread", "Spread", 2.0, 60.0, 12.0, spread), time ("Decay", "Decay", 10.0, 5000.0, 300.0, decay),
                           percent ("Level", "Level", level), pan (place) },
                 {}, true, false, make<ClapModule>() };
    }

    inline Kind metalKind (double tune, double noise, double hz, double decay, double level, double place, bool bell = false)
    {
        return { "Metal", { pitch ("Tune", "Tune", 48.0, 96.0, tune), percent ("Noise", "Noise", noise), tone ("Tone", "Tone", hz),
                            time ("Decay", "Decay", 10.0, 10000.0, 300.0, decay), percent ("Level", "Level", level), pan (place) },
                 {}, true, false, [=] { return std::unique_ptr<Module> (new MetalModule (bell)); } };
    }

    inline Kind outKind() { return { "Out", { percent ("Drive", "Drive", 0.0), percent ("Velocity", "Velocity", 70.0) }, { "" }, false, false, make<OutModule>() }; }

    // The keys are those of General MIDI. A new hit cuts the last one of the
    // same choke group, or without a group (0) of the same key
    inline Rack rack()
    {
        Rack r;

        const auto drum = [&r] (Kind kind, std::string id, std::string name, std::vector<int> keys, int choke)
        {
            r.pads.push_back ({ std::move (keys), (int) r.slots.size(), choke });
            r.slots.push_back ({ std::move (kind), id, name, name + " ", "" });
            r.cables.push_back ({ name, "Out" });
        };

        drum (strikeKind ({ 48.0, 30.0, 70.0, 0.0, 450.0, 10.0, 3500.0, 8.0, 95.0, 0.0 }, 1.5), "kick", "Kick", { 35, 36 }, 1);
        drum (strikeKind ({ 185.0, 7.0, 25.0, 40.0, 160.0, 85.0, 5000.0, 220.0, 68.0, 0.0 }, 1.78), "snare", "Snare", { 38, 40 }, 2);
        drum (clapKind (1200.0, 11.0, 230.0, 60.0, -10.0), "clap", "Clap", { 39 }, 0);
        drum (strikeKind ({ 480.0, 4.0, 8.0, 60.0, 45.0, 25.0, 3800.0, 10.0, 65.0, 15.0 }, 2.42), "rim", "Rim", { 37 }, 0);
        drum (metalKind (420.0, 35.0, 6800.0, 60.0, 50.0, 20.0), "closedHat", "Closed Hat", { 42, 44 }, 3);
        drum (metalKind (420.0, 35.0, 6300.0, 480.0, 50.0, 20.0), "openHat", "Open Hat", { 46 }, 3);
        drum (strikeKind ({ 110.0, 10.0, 90.0, 15.0, 420.0, 10.0, 1800.0, 40.0, 75.0, -15.0 }, 1.59, true), "tom", "Tom", { 41, 43, 45, 47, 48, 50 }, 0);
        drum (metalKind (510.0, 45.0, 5200.0, 1800.0, 40.0, -25.0), "cymbal", "Cymbal", { 49, 51, 52, 53, 55, 57, 59 }, 0);
        drum (metalKind (560.0, 0.0, 950.0, 300.0, 50.0, 25.0, true), "bell", "Bell", { 56 }, 0);

        r.slots.push_back ({ multiKind(), "multi", "Filter", "Filter ", "" });
        r.slots.push_back ({ lfoKind(), "lfo1", "LFO", "LFO ", "" });
        r.slots.push_back ({ envelopeKind(), "env1", "Env", "Env ", "" });
        r.slots.push_back ({ outKind(), "out", "Out", "Out ", "" });
        r.cables.push_back ({ "Filter", "Out" });   // so one cable is enough to send a drum through it

        // what a kit has no use for; MPE on: a note bends on its own
        r.fixed = { { "voiceMode", 0.0 }, { "voices", 16.0 }, { "unison", 1.0 }, { "detune", 0.0 }, { "spread", 0.0 }, { "glide", 0.0 },
                    { "glideMode", 0.0 }, { "bendRange", 2.0 }, { "mpe", 1.0 }, { "pan", 0.0 } };
        return std::move (r).finish();
    }
}
