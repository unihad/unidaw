#pragma once

// Sound of the built-in instrument "Rung", without engine or JUCE code: a
// sweepable-wave oscillator and a four-pole ladder low pass, the first two
// modules of a modular synth. Everything runs at twice the sample rate.
//
// Oscillator: one ramp per period that is folded or cut at a moving corner.
// Wave 0 is a rising ramp, 1 a triangle, 2 a falling saw, 3 a square, 4 a
// thin pulse, and everything between is a shape of its own, not a blend.
// Jumps are smoothed over two samples (polynomial band limiting).
//
// Ladder: four equal one-pole stages in a loop, solved without a delay in
// the feedback (trapezoidal rule). Only the node at its input limits, a
// little off centre: that holds the self-oscillation at a steady level on
// its pitch. The voice then passes a second soft limit.
//
// The numbers of the sound sit in Tuning.

#include "FilterCore.h"

#include <cstdint>
#include <utility>

namespace dawd::rung
{
    constexpr double pi = filter::pi;

    struct Tuning
    {
        static constexpr double drive = 0.4571;         // full oscillator level at the ladder
        static constexpr double feedback = 4.987;       // loop gain at full Peak (4 starts to oscillate)
        static constexpr double inputOffset = -0.1837;  // asymmetry of the limit at the input node
        static constexpr double outputDrive = 1.588, outputOffset = -0.0903;
        static constexpr double outputGain = 0.6002;
        static constexpr double lowCutHz = 20.7, outputLowCutHz = 3.0;
        static constexpr double topHz = 16975.0;        // the cutoff bends towards this
        static constexpr double cornerShift = 0.00415;  // a square is a little narrower than half
        static constexpr double pulseSlope = 1.02;      // between saw and square
        static constexpr double thinnest = 0.02;        // of a period, so the pulse never vanishes
        static constexpr double noise = 1.5;
    };

    inline double midiHz (double note) { return 440.0 * std::exp2 ((note - 69.0) / 12.0); }

    // Repeatable random numbers: every render sounds the same
    struct Random
    {
        uint32_t s = 0x52756e67;
        double next()   // -1 ... 1
        {
            s ^= s << 13;
            s ^= s >> 17;
            s ^= s << 5;
            return (double) s / 2147483648.0 - 1.0;
        }
    };

    class Oscillator
    {
    public:
        void setPhase (double p) { phase = p - std::floor (p); }

        // wave: 0 ... 4 (above). Constant between calls.
        void setWave (double wave)
        {
            wave = std::clamp (wave, 0.0, 4.0);

            if (wave == lastWave)
                return;

            lastWave = wave;
            const auto shifted = [] (double c) { return c > 0.0 && c < 1.0 ? std::max (c - Tuning::cornerShift, 1.0e-4) : c; };
            double c, top, end;   // the corner, the level before and behind it, the level at the end

            if (wave <= 1.0)
            {
                c = shifted (1.0 - 0.5 * wave);
                before = top = 1.0;
                end = 1.0 - 2.0 * (1.0 - c) / c;
            }
            else if (wave <= 2.0)
            {
                c = shifted (0.5 * (2.0 - wave));
                before = -1.0 + 2.0 * c / (1.0 - c);
                top = 1.0;
                end = -1.0;
            }
            else
            {
                c = shifted (std::min (0.5 * (wave - 2.0), 1.0 - Tuning::thinnest));
                before = -1.0;
                top = 1.0;
                end = 1.0 - 2.0 * Tuning::pulseSlope * std::max (0.0, 3.0 - wave) * (1.0 - c);
            }

            corner = c;
            rise = c > 0.0 ? (before + 1.0) / c : 0.0;
            fall = c < 1.0 ? (end - top) / (1.0 - c) : 0.0;
            after = top;
            cornerJump = c > 0.0 && c < 1.0 ? top - before : 0.0;
            wrapJump = (c > 0.0 ? -1.0 : top) - (c < 1.0 ? end : before);
        }

        // step: periods per (oversampled) sample
        double next (double step)
        {
            double y = phase < corner ? -1.0 + rise * phase : after + fall * (phase - corner);
            y += 0.5 * wrapJump * smooth (phase, step);

            if (cornerJump != 0.0)
                y += 0.5 * cornerJump * smooth (phase < corner ? phase - corner + 1.0 : phase - corner, step);

            phase += step;

            if (phase >= 1.0)
                phase -= 1.0;

            return y;
        }

    private:
        static double smooth (double t, double d)
        {
            if (t < d)        { t /= d; return t + t - t * t - 1.0; }
            if (t > 1.0 - d)  { t = (t - 1.0) / d; return t * t + t + t + 1.0; }
            return 0.0;
        }

        double phase = 0.0, lastWave = -1.0;
        double corner = 0.0, before = 1.0, after = 1.0, rise = 0.0, fall = 0.0, cornerJump = 0.0, wrapJump = 0.0;
    };

    // tanh within 0.0001, much cheaper
    inline double limit (double x)
    {
        x = std::clamp (x, -4.9, 4.9);
        const double q = x * x;
        return x * (135135.0 + q * (17325.0 + q * (378.0 + q))) / (135135.0 + q * (62370.0 + q * (3150.0 + q * 28.0)));
    }

    class LowCut
    {
    public:
        void set (double hz, double rate) { a = std::exp (-2.0 * pi * hz / rate); }
        void reset() { x1 = y1 = 0.0; }
        double process (double x)
        {
            y1 = a * (y1 + x - x1);
            x1 = x;
            return y1;
        }

    private:
        double a = 1.0, x1 = 0.0, y1 = 0.0;
    };

    class Ladder
    {
    public:
        void reset() { state = {}; last = 0.0; }

        // g of the stages at a cutoff; the caller may slide between two values
        static double coefficient (double hz, double rate)
        {
            const double q = hz / Tuning::topHz, q2 = q * q;
            hz /= std::pow (1.0 + q2 * q2 * q2, 1.0 / 6.0);
            return std::tan (pi * std::min (hz / rate, 0.49));
        }

        double process (double x, double g, double k)
        {
            const double h = 1.0 / (1.0 + g), G = g * h;
            // last stage = a * node + b, with what the stages hold
            const double b = h * (state[3] + G * (state[2] + G * (state[1] + G * state[0])));
            const double a = G * G * G * G;
            static const double rest = limit (Tuning::inputOffset);

            // the node: u = x - k (a (limit (u) - rest) + b), Newton from the last value
            const double in = x - k * b, ka = k * a;
            double u = last, t = 0.0;

            for (int i = 0; i < 6; ++i)
            {
                t = limit (u + Tuning::inputOffset);
                const double move = (u + ka * (t - rest) - in) / (1.0 + ka * (1.0 - t * t));
                u -= move;

                if (std::abs (move) < 1.0e-6)
                    break;
            }

            last = u;
            double v = limit (u + Tuning::inputOffset) - rest;

            for (auto& s : state)
            {
                const double y = G * v + h * s;
                s = 2.0 * y - s;
                v = y;
            }

            return v;
        }

    private:
        std::array<double, 4> state {};
        double last = 0.0;
    };

    // Attack straight, decay and release exponential
    struct EnvelopeTimes { double attack = 0.002, decay = 0.4, sustain = 0.7, release = 0.2; };

    class Envelope
    {
    public:
        void start() { stage = Stage::attack; }
        void stop()  { if (stage != Stage::off) stage = Stage::release; }
        void kill()  { stage = Stage::off; level = 0.0; }
        bool active() const { return stage != Stage::off; }

        double next (const EnvelopeTimes& t, double rate)
        {
            switch (stage)
            {
                case Stage::off:
                    return 0.0;

                case Stage::attack:
                    level += 1.0 / (std::max (t.attack, 0.0005) * rate);
                    if (level >= 1.0) { level = 1.0; stage = Stage::hold; }
                    break;

                case Stage::hold:
                    // times are until 40 dB below
                    level += (t.sustain - level) * std::min (1.0, 4.6 / (std::max (t.decay, 0.001) * rate));
                    break;

                case Stage::release:
                    level -= level * std::min (1.0, 4.6 / (std::max (t.release, 0.001) * rate));
                    if (level < 1.0e-5) kill();
                    break;
            }

            return level;
        }

    private:
        enum class Stage { off, attack, hold, release };
        Stage stage = Stage::off;
        double level = 0.0;
    };

    struct Settings
    {
        struct Osc { double wave = 2.0, pitch = 0.0, mix = 1.0; };   // wave 0 ... 4, semitones, 0 ... 1
        std::array<Osc, 3> osc {};
        double noise = 0.0;           // 0 ... 1
        double wander = 0.5;          // 0 ... 1: tuning per voice and slow drift
        double cutoff = 1000.0;       // Hz
        double peak = 0.0;            // 0 ... 1
        double keys = 0.0;            // 0 ... 1: cutoff follows the note, from C4
        double sweep = 0.0;           // semitones the second envelope moves the cutoff
        EnvelopeTimes amp, sweepTimes;
        double velocity = 0.5;        // 0 ... 1
        double output = 1.0;          // gain
    };

    class Voice
    {
    public:
        int note = -1;
        bool held = false, pedal = false;   // key down; kept by the pedal
        uint32_t age = 0;

        void prepare (double oversampledRate, uint32_t seed)
        {
            rate = oversampledRate;
            random.s = seed;
            inputCut.set (Tuning::lowCutHz, rate);
            outputCut.set (Tuning::outputLowCutHz, rate);

            for (size_t i = 0; i < osc.size(); ++i)
            {
                osc[i].setPhase (0.5 + 0.5 * random.next());
                spread[i] = random.next();
                drift[i] = slow[i] = 0.0;
            }

            lastNoise = 0.0;
            silence();
        }

        void silence()
        {
            note = -1;
            held = pedal = false;
            amp.kill();
            sweep.kill();
            ladder.reset();
            inputCut.reset();
            outputCut.reset();
            fresh = true;
        }

        bool active() const { return amp.active(); }

        void start (int newNote, double newVelocity)
        {
            if (! amp.active())
                silence();

            note = newNote;
            velocity = newVelocity;
            held = true;
            pedal = false;
            amp.start();
            sweep.start();
        }

        void stop()
        {
            held = pedal = false;
            amp.stop();
            sweep.stop();
        }

        // Once per block of `steps` calls of next()
        void control (const Settings& s, double bend, int steps)
        {
            const double seconds = steps / rate, w = s.wander * s.wander;

            for (size_t i = 0; i < osc.size(); ++i)
            {
                // random walk with a pull to the middle, smoothed: 1.2 cents at full Wander
                slow[i] += -slow[i] * seconds / 0.3 + random.next() * std::sqrt (seconds) * 5.5;
                drift[i] += (slow[i] - drift[i]) * std::min (1.0, seconds / 0.03);
                const double cents = w * (25.0 * spread[i] + 1.2 * drift[i]);
                step[i] = std::min (0.45, midiHz (note + bend + s.osc[i].pitch + cents / 100.0) / rate);
                osc[i].setWave (s.osc[i].wave);
            }

            const double env = sweep.next (s.sweepTimes, rate / steps);
            const double hz = s.cutoff * std::exp2 ((s.sweep * env + s.keys * (note + bend - 60.0)) / 12.0);
            goalG = Ladder::coefficient (std::max (hz, 5.0), rate);
            goalK = Tuning::feedback * s.peak;
            gain = 1.0 - s.velocity * (1.0 - velocity * velocity);

            if (fresh)
            {
                g = goalG;
                k = goalK;
                level = gain;
            }

            fresh = false;
            slideG = (goalG - g) / steps;
            slideK = (goalK - k) / steps;
            slideLevel = (gain - level) / steps;
        }

        double next (const Settings& s)
        {
            double x = 0.0;

            for (size_t i = 0; i < osc.size(); ++i)
                if (s.osc[i].mix > 0.0)
                    x += s.osc[i].mix * osc[i].next (step[i]);

            if (s.noise > 0.0)
            {
                // two in a row averaged: most of the noise stays below the original rate
                const double n = random.next();
                x += s.noise * s.noise * Tuning::noise * (n + lastNoise);
                lastNoise = n;
            }

            g += slideG;
            k += slideK;
            level += slideLevel;
            static const double rest = limit (Tuning::outputOffset);
            // a breath of noise, as the ladder needs something to start oscillating from
            const double v = outputCut.process (ladder.process (inputCut.process (x) * Tuning::drive + 1.0e-5 * random.next(), g, k));
            const double y = (limit (Tuning::outputDrive * v + Tuning::outputOffset) - rest) / Tuning::outputDrive;
            return y * Tuning::outputGain * level * amp.next (s.amp, rate);
        }

    private:
        std::array<Oscillator, 3> osc;
        std::array<double, 3> step {}, spread {}, slow {}, drift {};
        Ladder ladder;
        LowCut inputCut, outputCut;
        Envelope amp, sweep;
        Random random;
        double lastNoise = 0.0, rate = 88200.0, velocity = 1.0, gain = 1.0, level = 1.0;
        double g = 0.0, k = 0.0, goalG = 0.0, goalK = 0.0, slideG = 0.0, slideK = 0.0, slideLevel = 0.0;
        bool fresh = true;
    };

    class Synth
    {
    public:
        static constexpr int voiceCount = 8;

        void prepare (double sampleRate)
        {
            oversampler.reset();
            Random seeds;

            for (auto& v : voices)
            {
                seeds.next();
                v.prepare (2.0 * sampleRate, seeds.s);
                v.age = 0;   // the same voices in turn in every render
            }

            clock = 0;
            left = 0;
            pedalDown = false;
            bend = 0.0;
        }

        void setSettings (const Settings& s) { settings = s; }

        void noteOn (int note, double velocity)
        {
            Voice* v = nullptr;

            for (auto& c : voices)            // the same key again: its own voice
                if (c.active() && c.note == note)
                    v = &c;

            for (auto& c : voices)            // a free one, in turn: each has its own tuning
                if (! c.active() && (v == nullptr || (! v->active() && c.age < v->age)))
                    v = &c;

            if (v == nullptr)                 // all busy: the oldest one, released ones first
            {
                for (auto& c : voices)
                    if (v == nullptr || std::make_pair (c.held || c.pedal, c.age) < std::make_pair (v->held || v->pedal, v->age))
                        v = &c;
            }

            v->start (note, velocity);
            v->age = ++clock;
            left = 0;
        }

        void noteOff (int note)
        {
            for (auto& v : voices)
                if (v.held && v.note == note)
                {
                    if (pedalDown) { v.held = false; v.pedal = true; }
                    else v.stop();
                }
        }

        void setPedal (bool down)
        {
            pedalDown = down;

            if (! down)
                for (auto& v : voices)
                    if (v.pedal)
                        v.stop();
        }

        void setBend (double semitones) { bend = semitones; }

        void releaseAll()
        {
            pedalDown = false;

            for (auto& v : voices)
                v.stop();
        }

        void silence()
        {
            for (auto& v : voices)
                v.silence();

            oversampler.reset();
        }

        // One mono sample
        double next()
        {
            if (left == 0)
            {
                for (auto& v : voices)
                    if (v.active())
                        v.control (settings, bend, 2 * controlBlock);

                left = controlBlock;
            }

            --left;
            return settings.output * oversampler.process (0.0, [this] (double) {
                double y = 0.0;

                for (auto& v : voices)
                    if (v.active())
                        y += v.next (settings);

                return y;
            });
        }

    private:
        static constexpr int controlBlock = 16;
        std::array<Voice, voiceCount> voices;
        filter::Oversampler oversampler;   // only its way down
        Settings settings;
        uint32_t clock = 0;
        int left = 0;
        bool pedalDown = false;
        double bend = 0.0;
    };
}
