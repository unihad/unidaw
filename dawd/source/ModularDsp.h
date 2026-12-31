#pragma once

// Modular synth engine, without engine or JUCE code. An instrument is a Rack:
// a list of modules with their knobs. Cables carry the sound from any output
// to any input, also back (a loop then hears the sample before); routes move
// any knob by a source, per voice. Only modules the output hears are
// computed, so an unpatched module costs nothing.
//
// New module: a class from Module, a Kind that lists its knobs and inputs,
// and a slot in a Rack. Sound on a cable: a full oscillator is `full` high.
// Everything runs at twice the sample rate; knobs, routes, envelopes and
// LFOs move every controlBlock samples and the modules slide in between.
// The place in the song comes from outside (Synth::setSong) and reaches every
// module as Context::quarters.

#include "GyreDsp.h"
#include "RungDsp.h"

#include <functional>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

namespace dawd::modular
{
    constexpr double full = 0.25;      // peak of a full oscillator on a cable
    constexpr int controlBlock = 16;   // samples between two moves of the knobs
    constexpr int maxSteps = 2 * controlBlock;

    //==========================================================================
    struct ParamSpec
    {
        std::string id, name, unit;
        double low = 0.0, high = 1.0, start = 0.0;
        double middle = 0.0;                // value at half the knob; 0 = linear
        int decimals = 1;
        std::vector<std::string> choices;   // a switch: the value is the index
        bool target = true;                 // a route may move it
        bool isNote = false;                // MIDI note, shown in Hz

        double skew() const { return middle == 0.0 ? 1.0 : std::log (0.5) / std::log ((middle - low) / (high - low)); }

        double toValue (double norm) const
        {
            norm = std::clamp (norm, 0.0, 1.0);
            return low + (high - low) * (middle == 0.0 ? norm : std::pow (norm, 1.0 / skew()));
        }

        double toNorm (double value) const
        {
            const double x = std::clamp ((value - low) / (high - low), 0.0, 1.0);
            return middle == 0.0 ? x : std::pow (x, skew());
        }
    };

    // What a module gets with every move of the knobs
    struct Context
    {
        double rate = 88200.0;   // oversampled
        double note = 60.0;      // pitch of the voice with glide, bend, tune and detune
        double wander = 0.0;     // 0 ... 1
        int key = 60;            // the note itself
        double place = 0.0;      // -1 ... 1 within the unison
        int steps = maxSteps;    // samples (oversampled) until the next move
        double quarters = 0.0;   // place in the song at the next move, in quarter notes
        int slot = 0;            // of a source: its place in the rack
    };

    class Module
    {
    public:
        virtual ~Module() = default;
        virtual void prepare (double /*oversampledRate*/, uint32_t /*seed*/) {}
        virtual void reset() {}                       // silent, before a voice starts from nothing
        virtual void key (int /*note*/) {}            // of the next start()
        virtual void start (double /*velocity*/) {}   // key down (not on a legato note)
        virtual void stop() {}                        // key up
        virtual bool active() const { return false; } // only asked of the last module, in a kit of the drum
        virtual double pan() const { return 0.0; }    // -1 ... 1, only asked of a drum
        // p: the knobs in the order of the Kind
        virtual void control (const double* /*p*/, const Context&) {}
        // in: one buffer per input, null without a cable. n <= maxSteps
        virtual void process (const double* const* /*in*/, double* /*out*/, int /*n*/) {}
        virtual double value() const { return 0.0; }  // of a source, after control()
    };

    struct Kind
    {
        std::string name;
        std::vector<ParamSpec> params;
        std::vector<std::string> inputs;   // "" = the only one, named like the module
        bool output = false;               // has a sound output
        bool source = false;               // moves knobs (envelope, LFO)
        std::function<std::unique_ptr<Module>()> create;
    };

    //==========================================================================
    // Modules

    // The sweeping oscillator of RungDsp.h with a level and an FM input
    class OscModule : public Module
    {
    public:
        void prepare (double, uint32_t seed) override
        {
            random.s = seed;
            osc.setPhase (0.5 + 0.5 * random.next());
            spread = random.next();
            slow = drift = 0.0;
        }

        void reset() override { fresh = true; }

        void control (const double* p, const Context& c) override
        {
            const double seconds = c.steps / c.rate, w = c.wander * c.wander;
            slow += -slow * seconds / 0.3 + random.next() * std::sqrt (seconds) * 5.5;
            drift += (slow - drift) * std::min (1.0, seconds / 0.03);
            step = std::min (0.45, rung::midiHz (c.note + p[1] + w * (0.25 * spread + 0.012 * drift)) / c.rate);
            osc.setWave (p[0] / 25.0);
            const double goalLevel = full * p[2] / 100.0, goalFm = p[3] / (100.0 * full);

            if (fresh)
            {
                level = goalLevel;
                fm = goalFm;
            }

            fresh = false;
            slideLevel = (goalLevel - level) / c.steps;
            slideFm = (goalFm - fm) / c.steps;
        }

        void process (const double* const* in, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
            {
                level += slideLevel;
                fm += slideFm;
                // the frequency never turns round: a full oscillator reaches down to 0 Hz
                const double s = in[0] == nullptr ? step : step * std::clamp (1.0 + fm * in[0][i], 0.0, 0.45 / step);
                out[i] = level * osc.next (s);
            }
        }

    private:
        rung::Oscillator osc;
        rung::Random random;
        double spread = 0.0, slow = 0.0, drift = 0.0, step = 0.0;
        double level = 0.0, fm = 0.0, slideLevel = 0.0, slideFm = 0.0;
        bool fresh = true;
    };

    class NoiseModule : public Module
    {
    public:
        void prepare (double, uint32_t seed) override { random.s = seed; }
        void control (const double* p, const Context&) override { level = full * rung::Tuning::noise * p[0] * p[0] / 10000.0; }

        void process (const double* const*, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
            {
                // two in a row averaged: most of the noise stays below the original rate
                const double x = random.next();
                out[i] = level * (x + last);
                last = x;
            }
        }

    private:
        rung::Random random;
        double level = 0.0, last = 0.0;
    };

    // The ladder low pass of RungDsp.h with the soft limit behind it
    class LadderModule : public Module
    {
    public:
        void prepare (double rate, uint32_t seed) override
        {
            random.s = seed;
            inputCut.set (rung::Tuning::lowCutHz, rate);
            outputCut.set (rung::Tuning::outputLowCutHz, rate);
        }

        void reset() override
        {
            ladder.reset();
            inputCut.reset();
            outputCut.reset();
            fresh = true;
        }

        void control (const double* p, const Context& c) override
        {
            const double hz = rung::midiHz (p[0] + p[2] / 100.0 * (c.note - 60.0));
            const double goalG = rung::Ladder::coefficient (std::max (hz, 5.0), c.rate), goalK = rung::Tuning::feedback * p[1] / 100.0;

            if (fresh)
            {
                g = goalG;
                k = goalK;
            }

            fresh = false;
            slideG = (goalG - g) / c.steps;
            slideK = (goalK - k) / c.steps;
        }

        void process (const double* const* in, double* out, int n) override
        {
            using T = rung::Tuning;
            static const double rest = rung::limit (T::outputOffset);

            for (int i = 0; i < n; ++i)
            {
                g += slideG;
                k += slideK;
                const double x = in[0] == nullptr ? 0.0 : in[0][i] / full;
                // a breath of noise, as the ladder needs something to start oscillating from
                const double v = outputCut.process (ladder.process (inputCut.process (x) * T::drive + 1.0e-5 * random.next(), g, k));
                out[i] = (rung::limit (T::outputDrive * v + T::outputOffset) - rest) / T::outputDrive * T::outputGain;
            }
        }

    private:
        rung::Ladder ladder;
        rung::LowCut inputCut, outputCut;
        rung::Random random;
        double g = 0.0, k = 0.0, slideG = 0.0, slideK = 0.0;
        bool fresh = true;
    };

    // Low, band, high pass or notch (FilterCore.h)
    class MultiModule : public Module
    {
    public:
        void prepare (double rate, uint32_t) override { filter.prepare (rate); }
        void reset() override { filter.reset(); }

        void control (const double* p, const Context& c) override
        {
            const double hz = rung::midiHz (p[0] + p[2] / 100.0 * (c.note - 60.0));
            filter.set ((filter::Shape) (int) p[3], p[4] > 0.5 ? 4 : 2, hz, p[1], c.steps);
        }

        void process (const double* const* in, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
                out[i] = full * filter.process (in[0] == nullptr ? 0.0 : in[0][i] / full);
        }

    private:
        filter::Filter filter;
    };

    class EnvelopeModule : public Module
    {
    public:
        void reset() override { env.kill(); }
        void start (double) override { env.start(); }
        void stop() override { env.stop(); }
        double value() const override { return level; }

        void control (const double* p, const Context& c) override
        {
            level = env.next ({ p[0] / 1000.0, p[1] / 1000.0, p[2] / 100.0, p[3] / 1000.0 }, c.rate / c.steps);
        }

    private:
        rung::Envelope env;
        double level = 0.0;
    };

    // Length of an LFO turn in quarter notes (D = dotted, T = triplet); 0 =
    // Free. Songs store the place in the list: add new ones at the end
    inline const std::vector<std::pair<std::string, double>>& noteValues()
    {
        static const std::vector<std::pair<std::string, double>> v {
            { "Free", 0.0 }, { "4/1", 16.0 }, { "2/1", 8.0 }, { "1/1", 4.0 }, { "1/2D", 3.0 }, { "1/2", 2.0 }, { "1/2T", 4.0 / 3.0 }, { "1/4D", 1.5 }, { "1/4", 1.0 },
            { "1/4T", 2.0 / 3.0 }, { "1/8D", 0.75 }, { "1/8", 0.5 }, { "1/8T", 1.0 / 3.0 }, { "1/16D", 0.375 }, { "1/16", 0.25 }, { "1/16T", 1.0 / 6.0 }, { "1/32", 0.125 } };
        return v;
    }

    inline double quartersOf (double sync) { return noteValues()[(size_t) std::clamp ((int) sync, 0, (int) noteValues().size() - 1)].second; }

    // Free: Rate in Hz, starts with every key. With a note value its place in
    // the song is its phase: all notes move together. -1 ... 1
    class LfoModule : public Module
    {
    public:
        void prepare (double, uint32_t seed) override { random.s = seed; }

        void start (double) override
        {
            phase = age = 0.0;
            held = random.next();
        }

        double value() const override { return level; }

        void control (const double* p, const Context& c) override
        {
            const double fade = p[2] > 0.0 ? std::min (1.0, 1000.0 * age / p[2]) : 1.0;
            const double seconds = c.steps / c.rate;

            if (const double length = quartersOf (p[3]); length > 0.0)
            {
                const double turn = std::floor (c.quarters / length);
                phase = c.quarters / length - turn;
                held = gyre::drawAt (turn, (uint32_t) c.slot);
                level = fade * shape ((int) p[1]);
                age += seconds;
                return;
            }

            level = fade * shape ((int) p[1]);
            age += seconds;
            phase += p[0] * seconds;

            if (phase >= 1.0)
            {
                phase -= std::floor (phase);
                held = random.next();
            }
        }

    private:
        double shape (int s) const
        {
            switch (s)
            {
                case 0:  return std::sin (2.0 * rung::pi * phase);
                case 1:  return phase < 0.25 ? 4.0 * phase : phase < 0.75 ? 2.0 - 4.0 * phase : 4.0 * phase - 4.0;
                case 2:  return 2.0 * phase - 1.0;
                case 3:  return 1.0 - 2.0 * phase;
                case 4:  return phase < 0.5 ? 1.0 : -1.0;
                default: return held;
            }
        }

        rung::Random random;
        double phase = 0.0, age = 0.0, held = 0.0, level = 0.0;
    };

    // Last module of every rack: its envelope is the life of the voice
    class AmpModule : public Module
    {
    public:
        void reset() override { env.kill(); fresh = true; }
        void start (double v) override { velocity = v; env.start(); }
        void stop() override { env.stop(); }
        bool active() const override { return env.active(); }

        void control (const double* p, const Context& c) override
        {
            rate = c.rate;
            times = { p[0] / 1000.0, p[1] / 1000.0, p[2] / 100.0, p[3] / 1000.0 };
            const double goal = (1.0 - p[4] / 100.0 * (1.0 - velocity * velocity)) * p[5] / 100.0;

            if (fresh)
                gain = goal;

            fresh = false;
            slide = (goal - gain) / c.steps;
        }

        void process (const double* const* in, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
            {
                gain += slide;
                const double e = env.next (times, rate);   // runs without a cable too
                out[i] = in[0] == nullptr ? 0.0 : in[0][i] * gain * e;
            }
        }

    private:
        rung::Envelope env;
        rung::EnvelopeTimes times;
        double velocity = 1.0, gain = 1.0, slide = 0.0, rate = 88200.0;
        bool fresh = true;
    };

    //==========================================================================
    // Kinds

    inline ParamSpec percent (std::string id, std::string name, double start) { return { id, name, "%", 0.0, 100.0, start }; }
    inline ParamSpec milliseconds (std::string id, std::string name, double start) { return { id, name, "ms", 0.5, 10000.0, start, 300.0 }; }

    // Ten octaves: a tenth of the knob is an octave
    inline ParamSpec cutoff (double start)
    {
        ParamSpec p { "Cutoff", "Cutoff", "Hz", 16.0, 136.0, start };
        p.isNote = true;
        return p;
    }

    inline ParamSpec choice (std::string id, std::string name, std::vector<std::string> names, int start = 0)
    {
        ParamSpec p { id, name, "", 0.0, (double) names.size() - 1.0, (double) start };
        p.choices = std::move (names);
        p.target = false;
        return p;
    }

    // Speed of an LFO: Free (its Rate) or a note value
    inline ParamSpec syncChoice()
    {
        std::vector<std::string> names;

        for (auto& v : noteValues())
            names.push_back (v.first);

        return choice ("Sync", "Sync", names);
    }

    template <typename Type>
    std::function<std::unique_ptr<Module>()> make() { return [] { return std::unique_ptr<Module> (new Type()); }; }

    inline Kind oscKind()
    {
        return { "Oscillator", { percent ("Wave", "Wave", 50.0), { "Pitch", "Pitch", "st", -36.0, 36.0, 0.0, 0.0, 2 }, percent ("Level", "Level", 0.0), percent ("Fm", "FM", 0.0) },
                 { "FM" }, true, false, make<OscModule>() };
    }

    inline Kind noiseKind() { return { "Noise", { percent ("Level", "Level", 0.0) }, {}, true, false, make<NoiseModule>() }; }

    inline Kind ladderKind()
    {
        return { "Ladder filter", { cutoff (96.0), percent ("Peak", "Peak", 0.0), percent ("Keys", "Keys", 0.0) }, { "" }, true, false, make<LadderModule>() };
    }

    inline Kind multiKind()
    {
        return { "Multimode filter", { cutoff (96.0), { "Peak", "Peak", "dB", 0.0, 36.0, 0.0 }, percent ("Keys", "Keys", 0.0),
                                       choice ("Shape", "Shape", { "Low Pass", "Band Pass", "High Pass", "Notch" }), choice ("Slope", "Slope", { "12 dB", "24 dB" }) },
                 { "" }, true, false, make<MultiModule>() };
    }

    inline Kind envelopeKind()
    {
        return { "Envelope", { milliseconds ("Attack", "Attack", 2.0), milliseconds ("Decay", "Decay", 400.0), percent ("Sustain", "Sustain", 0.0), milliseconds ("Release", "Release", 150.0) },
                 {}, false, true, make<EnvelopeModule>() };
    }

    inline Kind lfoKind()
    {
        return { "LFO", { { "Rate", "Rate", "Hz", 0.02, 50.0, 5.0, 4.0, 2 }, choice ("Shape", "Shape", { "Sine", "Triangle", "Saw Up", "Saw Down", "Square", "Random" }),
                          { "Fade", "Fade", "ms", 0.0, 10000.0, 0.0, 1000.0 }, syncChoice() },
                 {}, false, true, make<LfoModule>() };
    }

    inline Kind ampKind()
    {
        return { "Amp", { milliseconds ("Attack", "Attack", 2.0), milliseconds ("Decay", "Decay", 400.0), percent ("Sustain", "Sustain", 80.0), milliseconds ("Release", "Release", 150.0),
                          percent ("Velocity", "Velocity", 50.0), percent ("Level", "Level", 100.0) },
                 { "" }, false, false, make<AmpModule>() };
    }

    //==========================================================================
    // Knobs of every instrument, in front of those of the modules
    struct Global { enum { voiceMode, voices, unison, detune, spread, glide, glideMode, bendRange, mpe, tune, pan, wander, output }; };
    enum class Mode { poly, mono, legato };

    constexpr int maxNotes = 16, maxUnison = 8, voicePool = 32;

    inline std::vector<ParamSpec> globalSpecs()
    {
        const auto fixed = [] (ParamSpec p) { p.target = false; return p; };
        return { choice ("voiceMode", "Voice Mode", { "Poly", "Mono", "Legato" }),
                 fixed ({ "voices", "Voices", "", 1.0, (double) maxNotes, 8.0, 0.0, 0 }),
                 fixed ({ "unison", "Unison", "", 1.0, (double) maxUnison, 1.0, 0.0, 0 }),
                 fixed ({ "detune", "Detune", "ct", 0.0, 100.0, 15.0 }),
                 fixed (percent ("spread", "Spread", 50.0)),
                 fixed ({ "glide", "Glide", "ms", 0.0, 5000.0, 0.0, 300.0 }),
                 choice ("glideMode", "Glide Mode", { "Always", "Overlap" }),
                 fixed ({ "bendRange", "Bend Range", "st", 0.0, 24.0, 2.0, 0.0, 0 }),
                 choice ("mpe", "MPE", { "Off", "On" }),
                 { "tune", "Tune", "st", -36.0, 36.0, 0.0, 0.0, 2 },
                 { "pan", "Pan", "%", -100.0, 100.0, 0.0 },
                 fixed (percent ("wander", "Wander", 30.0)),
                 fixed ({ "output", "Output", "dB", -40.0, 12.0, 0.0 }) };
    }

    struct Slot
    {
        Kind kind;
        std::string id, name;          // id also names it as a source ("env1")
        std::string before, after;     // around the name of its knobs: "Ladder " Cutoff, Wave " 1"
    };

    struct Cable { std::string from, to; double level = 1.0; };   // names of an output and an input, -1 ... 1

    struct Route { std::string source, target; double depth = 0.0; };   // source id, id of the knob, share of its range

    struct Param
    {
        ParamSpec spec;
        std::string id, name;
        int slot = -1;         // -1: Global
        bool hidden = false;   // fixed, no knob
    };

    // A drum of a kit: the module that sounds, the keys that play it, and the
    // group a new hit cuts (0 = only its own key)
    struct Pad { std::vector<int> keys; int slot = 0, choke = 0; };

    struct Rack
    {
        std::vector<Slot> slots;       // the last one is the output of the voice
        std::vector<Cable> cables;     // out of the box
        std::vector<Pad> pads;         // of a kit: every note is a one-shot of one drum; empty = a synth
        std::vector<std::pair<std::string, double>> fixed;   // knobs of globalSpecs() it does not have, with their value
        std::vector<Param> params;     // filled by finish()
        std::vector<int> offsets;      // first knob of a slot
        bool folds = false;            // a choice of modules: the card hides those that are not heard. Their knobs start with their name

        Rack finish() &&
        {
            for (auto& g : globalSpecs())
            {
                params.push_back ({ g, g.id, g.name, -1 });

                for (auto& [id, value] : fixed)
                    if (id == g.id)
                    {
                        params.back().hidden = true;
                        params.back().spec.start = value;
                        params.back().spec.target = false;
                    }
            }

            for (size_t s = 0; s < slots.size(); ++s)
            {
                offsets.push_back ((int) params.size());

                for (auto& p : slots[s].kind.params)
                    params.push_back ({ p, slots[s].id + p.id, slots[s].before + p.name + slots[s].after, (int) s });
            }

            return std::move (*this);
        }

        // The drum of a key, -1 = none
        int padOf (int note) const
        {
            for (size_t p = 0; p < pads.size(); ++p)
                if (std::find (pads[p].keys.begin(), pads[p].keys.end(), note) != pads[p].keys.end())
                    return (int) p;

            return -1;
        }

        static std::string inputName (const Slot& s, const std::string& input) { return input.empty() ? s.name : s.name + " " + input; }

        std::vector<std::string> outputs() const
        {
            std::vector<std::string> names;

            for (auto& s : slots)
                if (s.kind.output)
                    names.push_back (s.name);

            return names;
        }

        std::vector<std::string> inputs() const
        {
            std::vector<std::string> names;

            for (auto& s : slots)
                for (auto& i : s.kind.inputs)
                    names.push_back (inputName (s, i));

            return names;
        }
    };

    // Sources that are not modules, behind the slots in the list of values
    struct Midi { enum { pressure, timbre, noteNumber, velocity, controllers, count = controllers + 128 }; };

    inline const std::vector<std::pair<std::string, std::string>>& midiSources()
    {
        static const std::vector<std::pair<std::string, std::string>> s {
            { "mpePressure", "MPE Pressure" }, { "mpeTimbre", "MPE Timbre" }, { "midiNote", "Note Number" }, { "midiVelocity", "Velocity" } };
        return s;
    }

    // Place of a source in the list of values: slots, then Midi. -1 = no such source
    inline int sourceIndex (const Rack& r, const std::string& id)
    {
        for (size_t s = 0; s < r.slots.size(); ++s)
            if (r.slots[s].kind.source && r.slots[s].id == id)
                return (int) s;

        for (size_t m = 0; m < midiSources().size(); ++m)
            if (midiSources()[m].first == id)
                return (int) (r.slots.size() + m);

        if (id.size() > 2 && id.size() < 6 && id.compare (0, 2, "cc") == 0 && id.find_first_not_of ("0123456789", 2) == std::string::npos)
            if (const int cc = std::stoi (id.substr (2)); cc < 128)
                return (int) r.slots.size() + Midi::controllers + cc;

        return -1;
    }

    //==========================================================================
    // Cables and routes, ready to run. Unknown names are left out.
    struct Patch
    {
        struct Wire { int from; double level; bool back; };
        struct Step { int slot; std::vector<std::vector<Wire>> inputs; };
        struct Target { int param; std::vector<std::pair<int, double>> moves; };

        std::vector<Step> order;
        bool loop = false;
        std::vector<int> sources;   // slots
        std::vector<Target> targets;

        Patch() = default;

        Patch (const Rack& rack, const std::vector<Cable>& cables, const std::vector<Route>& routes)
        {
            std::vector<int> seen (rack.slots.size(), 0);   // 1 on the way, 2 done

            std::function<void (int)> visit = [&] (int s)
            {
                seen[(size_t) s] = 1;
                const auto& slot = rack.slots[(size_t) s];
                Step step { s, {} };

                for (auto& input : slot.kind.inputs)
                {
                    step.inputs.emplace_back();

                    for (auto& c : cables)
                    {
                        if (c.to != Rack::inputName (slot, input) || c.level == 0.0)
                            continue;

                        for (size_t f = 0; f < rack.slots.size(); ++f)
                        {
                            if (! rack.slots[f].kind.output || rack.slots[f].name != c.from)
                                continue;

                            if (seen[f] == 0)
                                visit ((int) f);

                            const bool back = seen[f] == 1;
                            loop = loop || back;
                            step.inputs.back().push_back ({ (int) f, c.level, back });
                        }
                    }
                }

                seen[(size_t) s] = 2;
                order.push_back (std::move (step));
            };

            visit ((int) rack.slots.size() - 1);

            for (auto& r : routes)
            {
                const int source = sourceIndex (rack, r.source);
                int param = -1;

                for (size_t p = 0; p < rack.params.size(); ++p)
                    if (rack.params[p].id == r.target && rack.params[p].spec.target)
                        param = (int) p;

                if (source < 0 || param < 0)
                    continue;

                if (source < (int) rack.slots.size() && std::find (sources.begin(), sources.end(), source) == sources.end())
                    sources.push_back (source);

                auto t = std::find_if (targets.begin(), targets.end(), [&] (const Target& x) { return x.param == param; });

                if (t == targets.end())
                    t = targets.insert (targets.end(), { param, {} });

                t->moves.emplace_back (source, r.depth);
            }
        }
    };

    //==========================================================================
    class Voice
    {
    public:
        int note = -1, channel = 0;
        bool held = false, pedal = false;   // key down; kept by the pedal
        uint32_t age = 0;                   // the voices of one note share it
        int pad = -1;                       // the drum it plays, in a kit

        void prepare (const Rack& r, double oversampledRate, rung::Random& seeds)
        {
            rack = &r;
            context.rate = oversampledRate;
            modules.clear();

            for (auto& s : r.slots)
            {
                modules.push_back (s.kind.create());
                seeds.next();
                modules.back()->prepare (oversampledRate, seeds.s);
            }

            knobs.assign (r.params.size(), 0.0);
            values.assign (r.slots.size() + Midi::count, 0.0);
            sound.assign (r.slots.size(), {});
            age = 0;
            isPad.assign (r.slots.size(), false);

            for (auto& p : r.pads)
                isPad[(size_t) p.slot] = true;

            silence();
        }

        bool active() const { return pad < 0 ? modules.back()->active() : drum().active() && ! (cut && left + right < 1.0e-6); }

        // Out of the way of a new hit, within a few ms
        void choke() { cut = true; }
        bool choked() const { return cut; }

        // One hit of a drum, always from silence
        void hit (int newPad, int newNote, int newChannel, double newVelocity)
        {
            silence();
            pad = newPad;
            start (newNote, newChannel, newVelocity, newNote, 0.0, 1);
        }

        void silence()
        {
            pad = -1;
            cut = false;
            fade = 1.0;
            note = -1;
            held = pedal = false;
            fresh = true;

            for (auto& m : modules)
                m->reset();

            for (auto& s : sound)
                s.fill (0.0);
        }

        // from: pitch the glide starts at. place: -1 ... 1 within the unison
        void start (int newNote, int newChannel, double newVelocity, double from, double newPlace, int count)
        {
            if (pad < 0 && ! active())
                silence();

            place = newPlace;
            unisonGain = 1.0 / std::sqrt ((double) count);
            velocityNow = newVelocity;
            pitch = from;
            goTo (newNote, newChannel);

            for (size_t s = 0; s < modules.size(); ++s)
                if (heard ((int) s))
                {
                    modules[s]->key (newNote);
                    modules[s]->start (newVelocity);
                }
        }

        // Another note without a new start (legato)
        void goTo (int newNote, int newChannel)
        {
            note = newNote;
            channel = newChannel;
            glideFrom = pitch;
            held = true;
            pedal = false;
        }

        double currentPitch() const { return pitch; }
        void jump() { pitch = glideFrom = note; }   // no glide

        void stop()
        {
            held = pedal = false;

            for (auto& m : modules)
                m->stop();
        }

        // base: the knobs as set. midi: the values of Midi for this voice.
        // quarters: place in the song after these steps
        void control (const Patch& patch, const std::vector<double>& base, const double* midi, double bend, int steps, double quarters)
        {
            const auto slots = rack->slots.size();
            std::copy (midi, midi + Midi::count, values.begin() + (long) slots);
            values[slots + Midi::noteNumber] = note / 127.0;
            values[slots + Midi::velocity] = velocityNow;
            knobs = base;
            context.steps = steps;
            context.quarters = quarters;
            context.key = note;
            context.wander = base[Global::wander] / 100.0;
            context.place = place;

            // envelopes and LFOs first; their own knobs hear the last values
            move (patch, true);

            for (int s : patch.sources)
            {
                auto& m = *modules[(size_t) s];
                context.slot = s;
                m.control (knobs.data() + rack->offsets[(size_t) s], context);
                values[(size_t) s] = m.value();
            }

            move (patch, false);

            const double way = std::abs (note - glideFrom), seconds = base[Global::glide] / 1000.0;
            const double reach = seconds > 0.0 ? way * steps / context.rate / seconds : way + 1.0;
            pitch = std::abs (note - pitch) <= reach ? note : pitch + (note > pitch ? reach : -reach);
            context.note = pitch + bend + knobs[Global::tune] + place * base[Global::detune] / 100.0;

            for (auto& s : patch.order)
                if (heard (s.slot))
                    modules[(size_t) s.slot]->control (knobs.data() + rack->offsets[(size_t) s.slot], context);

            // equal power, both sides at 1 in the middle
            const double own = pad < 0 ? 0.0 : drum().pan();
            const double where = std::clamp (own + knobs[Global::pan] / 100.0 + place * base[Global::spread] / 100.0, -1.0, 1.0), angle = (where + 1.0) * rung::pi / 4.0;

            if (cut)
                fade = fade < 0.01 ? 0.0 : 0.7 * fade;

            const double gain = fade * unisonGain * std::sqrt (2.0);
            const double goalLeft = gain * std::cos (angle), goalRight = gain * std::sin (angle);

            if (fresh)
            {
                left = goalLeft;
                right = goalRight;
            }

            fresh = false;
            slideLeft = (goalLeft - left) / steps;
            slideRight = (goalRight - right) / steps;
        }

        // Adds n <= maxSteps samples (oversampled)
        void process (const Patch& patch, double* leftOut, double* rightOut, int n)
        {
            const int size = patch.loop ? 1 : n;
            std::array<std::array<double, maxSteps>, 2> sums;
            std::array<const double*, 2> in;

            for (int at = 0; at < n; at += size)
            {
                for (auto& step : patch.order)
                {
                    if (! heard (step.slot))
                        continue;

                    for (size_t i = 0; i < step.inputs.size() && i < sums.size(); ++i)
                    {
                        in[i] = nullptr;

                        if (step.inputs[i].empty())
                            continue;

                        std::fill (sums[i].begin(), sums[i].begin() + size, 0.0);

                        for (auto& w : step.inputs[i])
                        {
                            const auto& from = sound[(size_t) w.from];

                            // what comes back is limited, so no loop runs away
                            for (int k = 0; k < size; ++k)
                                sums[i][(size_t) k] += w.level * (w.back ? most * rung::limit (from[(size_t) k] / most) : from[(size_t) k]);
                        }

                        in[i] = sums[i].data();
                    }

                    modules[(size_t) step.slot]->process (in.data(), sound[(size_t) step.slot].data(), size);
                }

                const auto& last = sound.back();

                for (int k = 0; k < size; ++k)
                {
                    left += slideLeft;
                    right += slideRight;
                    leftOut[at + k] += left * last[(size_t) k];
                    rightOut[at + k] += right * last[(size_t) k];
                }
            }
        }

    private:
        // The other drums of the kit stay silent and cost nothing
        bool heard (int slot) const { return ! isPad[(size_t) slot] || (pad >= 0 && rack->pads[(size_t) pad].slot == slot); }
        const Module& drum() const { return *modules[(size_t) rack->pads[(size_t) pad].slot]; }

        void move (const Patch& patch, bool ofSources)
        {
            for (auto& t : patch.targets)
            {
                const auto& p = rack->params[(size_t) t.param];

                if ((p.slot >= 0 && rack->slots[(size_t) p.slot].kind.source) != ofSources)
                    continue;

                double x = p.spec.toNorm (knobs[(size_t) t.param]);

                for (auto& [source, depth] : t.moves)
                    x += depth * values[(size_t) source];

                knobs[(size_t) t.param] = p.spec.toValue (x);
            }
        }

        static constexpr double most = 4.0 * full;
        const Rack* rack = nullptr;
        std::vector<std::unique_ptr<Module>> modules;
        std::vector<double> knobs, values;
        std::vector<std::array<double, maxSteps>> sound;
        Context context;
        double velocityNow = 1.0, pitch = 60.0, glideFrom = 60.0, place = 0.0, unisonGain = 1.0;
        double left = 1.0, right = 1.0, slideLeft = 0.0, slideRight = 0.0;
        bool fresh = true;
        std::vector<bool> isPad;            // by slot
        bool cut = false;                   // choked: fade runs to 0
        double fade = 1.0;
    };

    //==========================================================================
    class Synth
    {
    public:
        void prepare (const Rack& rack, double sampleRate)
        {
            kit = rack.pads.empty() ? nullptr : &rack;
            rung::Random seeds;
            pool.resize (voicePool);

            for (auto& v : pool)
                v.prepare (rack, 2.0 * sampleRate, seeds);

            keys.clear();
            keys.reserve (256);
            channels.fill ({});
            controllerValues.fill (0.0);
            clock = 0;
            lastNote = -1.0;
            pedalDown = false;
            silence();
        }

        // The patch stays with the caller; it takes effect with the next sample
        void setPatch (const Patch* p) { patch = p; ahead = 0; }

        // All knobs in the order of Rack::params
        std::vector<double>& knobs() { return base; }

        void noteOn (int note, int channel, double velocity)
        {
            if (kit != nullptr)
            {
                hit (note, channel, velocity);
                return;
            }

            drop (note, channel);
            const bool others = ! keys.empty();

            if (keys.size() < keys.capacity())
                keys.push_back ({ note, channel });

            const auto mode = (Mode) (int) base[Global::voiceMode];
            const uint32_t newest = newestAge();
            ++clock;   // the age of this note
            const int count = std::clamp ((int) base[Global::unison], 1, maxUnison);
            const bool slides = base[Global::glide] > 0.0 && lastNote >= 0.0 && (base[Global::glideMode] < 0.5 || others);
            std::array<Voice*, maxUnison> chosen {};
            int have = 0;
            const auto take = [&] (uint32_t age)
            {
                for (auto& v : pool)
                    if (v.active() && v.age == age)
                    {
                        if (have == count)
                        {
                            v.silence();   // the unison got smaller
                            continue;
                        }

                        chosen[(size_t) have++] = &v;
                        v.age = clock;
                    }
            };

            double from = slides ? lastNote : note;

            if (mode != Mode::poly)
            {
                if (newest != 0)
                {
                    for (auto& v : pool)
                    {
                        if (! v.active())
                            continue;

                        if (v.age == newest && slides)
                            from = v.currentPitch();
                        else if (v.age != newest && (v.held || v.pedal))
                            v.stop();   // left over from Poly
                    }

                    // the same voices go on, without a new start
                    if (mode == Mode::legato && others)
                    {
                        for (auto& v : pool)
                            if (v.active() && v.age == newest)
                                goOn (v, note, channel, slides);

                        lastNote = note;
                        return;
                    }

                    take (newest);
                }
            }
            else
            {
                uint32_t same = 0;

                for (auto& v : pool)
                    if (v.active() && v.note == note && v.channel == channel)
                        same = std::max (same, v.age);

                if (same != 0)
                    take (same);   // the same key again: its own voices

                while (have == 0 ? notesSounding() >= std::clamp ((int) base[Global::voices], 1, maxNotes) || freeVoices() < count : have + freeVoices() < count)
                    take (oldestAge());
            }

            // free ones in turn: each has its own tuning
            while (have < count)
            {
                Voice* best = nullptr;

                for (auto& v : pool)
                    if (! v.active() && std::find (chosen.begin(), chosen.begin() + have, &v) == chosen.begin() + have
                        && (best == nullptr || v.age < best->age))
                        best = &v;

                if (best == nullptr)
                    break;

                chosen[(size_t) have++] = best;
            }

            for (int i = 0; i < have; ++i)
            {
                auto& v = *chosen[(size_t) i];
                v.start (note, channel, velocity, from, have > 1 ? 2.0 * i / (have - 1) - 1.0 : 0.0, have);
                v.age = clock;

                if (ahead > 0)
                    control (v, 2 * ahead);
            }

            lastNote = note;
        }

        void noteOff (int note, int channel)
        {
            if (kit != nullptr)
                return;   // a drum rings on

            const bool newest = ! keys.empty() && keys.back().note == note && keys.back().channel == channel;
            drop (note, channel);

            if ((Mode) (int) base[Global::voiceMode] != Mode::poly && ! keys.empty())
            {
                if (! newest)
                    return;

                // back to the key that is still down
                for (auto& v : pool)
                    if (v.active() && v.held && v.age == newestAge())
                        goOn (v, keys.back().note, keys.back().channel, base[Global::glide] > 0.0);

                lastNote = keys.back().note;
                return;
            }

            for (auto& v : pool)
                if (v.held && v.note == note && v.channel == channel)
                {
                    if (pedalDown) { v.held = false; v.pedal = true; }
                    else v.stop();
                }
        }

        void setPedal (bool down)
        {
            pedalDown = down;

            if (! down)
                for (auto& v : pool)
                    if (v.pedal)
                        v.stop();
        }

        // amount -1 ... 1, the others 0 ... 1. channel 0 ... 15
        void setBend (int channel, double amount) { channels[(size_t) channel].bend = amount; bendAll = amount; }
        void setPressure (int channel, double amount) { channels[(size_t) channel].pressure = amount; pressureAll = amount; }

        void setController (int channel, int number, double amount)
        {
            controllerValues[(size_t) number] = amount;

            if (number == 74)
            {
                channels[(size_t) channel].timbre = amount;
                timbreAll = amount;
            }
        }

        void releaseAll()
        {
            pedalDown = false;
            keys.clear();

            for (auto& v : pool)
                if (v.active())
                    v.stop();
        }

        void silence()
        {
            keys.clear();
            ahead = 0;

            for (auto& v : pool)
                v.silence();

            for (auto& o : halve)
                o.reset();
        }

        // The place of the next sample in the song and the speed from there, in
        // quarter notes. It runs on by itself until the next call
        void setSong (double quarters, double perSample) { song = quarters; songStep = perSample; }
        void setSongSpeed (double perSample) { songStep = perSample; }

        void render (float* leftOut, float* rightOut, int n)
        {
            const double gain = filter::dbToGain (base[Global::output]);

            while (n > 0)
            {
                if (ahead == 0)
                {
                    ahead = controlBlock;

                    for (auto& v : pool)
                        if (v.active())
                            control (v, maxSteps);
                }

                const int size = std::min (n, ahead);
                std::array<std::array<double, maxSteps>, 2> sum {};

                for (auto& v : pool)
                    if (v.active())
                        v.process (*patch, sum[0].data(), sum[1].data(), 2 * size);

                for (size_t side = 0; side < 2; ++side)
                {
                    const double* x = sum[side].data();
                    float* out = side == 0 ? leftOut : rightOut;

                    for (int i = 0; i < size; ++i)
                        out[i] = (float) (gain * halve[side].process (0.0, [&x] (double) { return *x++; }));
                }

                leftOut += size;
                rightOut += size;
                song += size * songStep;
                ahead -= size;
                n -= size;
            }
        }

    private:
        struct Key { int note, channel; };
        struct Channel { double bend = 0.0, pressure = 0.0, timbre = 0.5; };

        // A key of a kit
        void hit (int note, int channel, double velocity)
        {
            const int pad = kit->padOf (note);

            if (pad < 0)
                return;

            const int group = kit->pads[(size_t) pad].choke;
            Voice* best = nullptr;

            for (auto& v : pool)
            {
                if (! v.active())
                    continue;

                if (v.note == note || (group != 0 && kit->pads[(size_t) v.pad].choke == group))
                    v.choke();
            }

            // a free one, else the oldest, choked ones first
            const auto rank = [] (const Voice& v) { return std::make_tuple (v.active(), ! v.choked(), v.age); };

            for (auto& v : pool)
                if (best == nullptr || rank (v) < rank (*best))
                    best = &v;

            best->hit (pad, note, channel, velocity);
            best->age = ++clock;

            if (ahead > 0)
                control (*best, 2 * ahead);
        }

        void drop (int note, int channel)
        {
            keys.erase (std::remove_if (keys.begin(), keys.end(), [&] (const Key& k) { return k.note == note && k.channel == channel; }), keys.end());
        }

        static void goOn (Voice& v, int note, int channel, bool slides)
        {
            v.goTo (note, channel);

            if (! slides)
                v.jump();
        }

        uint32_t newestAge() const
        {
            uint32_t age = 0;

            for (auto& v : pool)
                if (v.active())
                    age = std::max (age, v.age);

            return age;
        }

        // Of the note to give up: released ones first
        uint32_t oldestAge() const
        {
            const Voice* best = nullptr;

            for (auto& v : pool)
                if (v.active() && v.age != clock
                    && (best == nullptr || std::make_pair (v.held || v.pedal, v.age) < std::make_pair (best->held || best->pedal, best->age)))
                    best = &v;

            return best != nullptr ? best->age : 0;
        }

        int notesSounding() const
        {
            int n = 0;

            for (size_t i = 0; i < pool.size(); ++i)
            {
                bool first = pool[i].active();

                for (size_t k = 0; first && k < i; ++k)
                    first = ! (pool[k].active() && pool[k].age == pool[i].age);

                n += first ? 1 : 0;
            }

            return n;
        }

        int freeVoices() const
        {
            return (int) std::count_if (pool.begin(), pool.end(), [] (const Voice& v) { return ! v.active(); });
        }

        void control (Voice& v, int steps)
        {
            // MPE: every note has its channel; the first channel bends all
            const bool perNote = base[Global::mpe] > 0.5;
            const auto& c = channels[(size_t) v.channel];
            const double range = base[Global::bendRange];
            const double bend = perNote ? channels[0].bend * range + (v.channel > 0 ? 48.0 * c.bend : 0.0) : bendAll * range;
            std::array<double, Midi::count> midi {};
            midi[Midi::pressure] = perNote ? c.pressure : pressureAll;
            midi[Midi::timbre] = perNote ? c.timbre : timbreAll;
            std::copy (controllerValues.begin(), controllerValues.end(), midi.begin() + Midi::controllers);
            v.control (*patch, base, midi.data(), bend, steps, song + 0.5 * steps * songStep);
        }

        std::vector<Voice> pool;
        std::vector<double> base;
        std::vector<Key> keys;             // down, in the order they came
        const Patch* patch = nullptr;
        const Rack* kit = nullptr;         // the rack, if it has pads
        std::array<filter::Oversampler, 2> halve;
        std::array<Channel, 16> channels {};
        std::array<double, 128> controllerValues {};
        double bendAll = 0.0, pressureAll = 0.0, timbreAll = 0.5, lastNote = -1.0;
        double song = 0.0, songStep = 0.0;   // quarter notes, and per sample
        uint32_t clock = 0;
        int ahead = 0;                     // samples until the knobs move again
        bool pedalDown = false;
    };

    //==========================================================================
    // Racks

    // "Trellis": three oscillators, noise, both filters, two envelopes, two LFOs
    inline Rack trellisRack()
    {
        Rack r;

        for (std::string n : { "1", "2", "3" })
        {
            r.slots.push_back ({ oscKind(), "osc" + n, "Osc " + n, "", " " + n });

            if (n == "1")
                r.slots.back().kind.params[2].start = 100.0;

            r.cables.push_back ({ "Osc " + n, "Ladder" });
        }

        r.slots.push_back ({ noiseKind(), "noise", "Noise", "Noise ", "" });
        r.slots.push_back ({ ladderKind(), "ladder", "Ladder", "Ladder ", "" });
        r.slots.push_back ({ multiKind(), "multi", "Filter", "Filter ", "" });

        for (std::string n : { "1", "2" })
            r.slots.push_back ({ lfoKind(), "lfo" + n, "LFO " + n, "LFO ", " " + n });

        for (std::string n : { "1", "2" })
            r.slots.push_back ({ envelopeKind(), "env" + n, "Env " + n, "Env ", " " + n });

        r.slots.push_back ({ ampKind(), "amp", "Amp", "Amp ", "" });
        r.cables.push_back ({ "Noise", "Ladder" });
        r.cables.push_back ({ "Ladder", "Amp" });
        return std::move (r).finish();
    }
}
