#pragma once

// "Tide", the envelopes of the modular synth, without engine or JUCE code.
// One envelope of one voice. Three kinds:
//
//   overshoot  rises in a straight line to well above full, then falls back.
//              No release knob: the release takes the time of the decay, or
//              is cut off at once with `fade` off. It comes in two uses:
//              for modulation it shows the overshoot, for the level of the
//              voice it stays full for a while, and soft notes swell late.
//   charge     a curve that slows down on its way up, like a capacitor
//   ramp       a straight rise; optionally `rounded` at both ends, or
//              `stepped` like a slow digital control
//
// Every fall is exponential and aims a little below zero, so it ends in finite
// time. The knobs go from 0 to 1; a rate is an exponential law of its
// knob plus a leak, which limits the longest times. next() is exact for any
// step length, so the sound does not depend on the size of a control block.
// The numbers of the sound sit in Tuning.

#include <algorithm>
#include <array>
#include <cmath>

namespace dawd::tide
{
    enum class Kind { overshoot, charge, ramp };
    enum class Use { modulation, level };       // makes a difference for overshoot only

    struct Settings
    {
        Kind kind = Kind::charge;
        Use use = Use::modulation;
        double attack = 0.1, decay = 0.4, sustain = 0.7, release = 0.35;   // 0 ... 1
        double velocity = 0.0;          // 0 ... 1: how much a soft note lowers the envelope
        double keyFollow = 0.0;         // 0 ... 1: higher notes are faster, 1 = about twice per octave
        bool fade = true;               // overshoot: release with the decay time, off = cut
        bool rounded = false;           // ramp
        bool stepped = false;           // ramp
    };

    struct Tuning
    {
        // per second: exp (top - slope * knob) + leak
        struct Law { double top, slope, leak; };

        static constexpr Law overshootAttack { 6.30407, 12.2595, 0.14508 };   // whole attacks per second
        static constexpr Law overshootDecay  { 7.85814, 14.6202, 0.08901 };
        static constexpr Law levelDecay      { 6.19067, 14.7052, 0.08655 };
        static constexpr Law chargeAttack    { 6.69360, 16.5282, 0.29378 };
        static constexpr Law chargeDecay     { 7.01575, 13.5466, 0.20996 };
        static constexpr Law rampAttack      { 5.30679, 9.3583, 0.01805 };
        static constexpr Law rampDecay       { 8.09092, 15.6190, 0.10875 };

        static constexpr double overshootTop = 1.3006;     // where the straight attack ends ...
        static constexpr double overshootLate = 43.5e-6;   // ... and the seconds it goes on after that
        static constexpr double chargeTarget = 1.40128;    // where the curve of charge aims
        static constexpr double cutRate = 700.0;           // overshoot with fade off

        // what the output lies below the state (it ends at zero)
        static constexpr double overshootSink = 0.01111, levelSink = 0.01320, chargeSink = 0.01322, rampSink = 0.05624;

        static constexpr double keyKnob = 0.00469, keyCentre = 52.0;    // knob per semitone, note without effect
        static constexpr double velocityBend = 0.7;

        // overshoot for the level: saturation, and the attack over its phase
        // 0 ... 1 as the smaller of a late and an early curve
        static constexpr double levelGain = 1.35412, levelDrive = 1.25822;
        static constexpr double late = 1.61540, lateEnd = 1.03620, latePower = 0.51939;
        static constexpr double early = 1.04351, earlyRate = 4.6880, earlyVelocity = 0.17694, blend = 1.67496;
        static constexpr double levelTop = 0.98;           // the decay starts at most from here

        // rounded: odd polynomial of 2x - 1
        static constexpr std::array<double, 4> round { 1.24813, 0.05040, -0.57816, 0.27963 };
        static constexpr double stepSeconds = 1.0 / 441.0;
    };

    class Envelope
    {
    public:
        void reset() { *this = {}; }

        // A second note on a sounding voice goes on from where the envelope is.
        // Velocity 0 ... 1
        void start (double noteNumber, double velocity)
        {
            note = noteNumber;
            touch = std::expm1 (Tuning::velocityBend * std::clamp (velocity, 0.0, 1.0)) / std::expm1 (Tuning::velocityBend);
            stage = Stage::attack;
            fresh = true;
        }

        void stop()
        {
            if (stage != Stage::off)
                stage = Stage::release;
        }

        // False once a released note is silent
        bool active() const { return stage != Stage::off; }

        // The value after the next `seconds`: 0 ... 1, overshoot for modulation up to 1.3
        double next (const Settings& s, double seconds)
        {
            const double full = 1.0 - std::clamp (s.velocity, 0.0, 1.0) * (1.0 - touch);   // of this note
            const double left = stage == Stage::attack ? rise (s, full, seconds) : seconds;

            if (stage == Stage::decay)
            {
                const double sink = sinkOf (s);
                fall (rate (decayOf (s), s.decay, s), full * (std::clamp (s.sustain, 0.0, 1.0) * (1.0 + sink) - sink), left);
            }
            else if (stage != Stage::attack)
            {
                const bool own = s.kind != Kind::overshoot;
                fall (own || s.fade ? rate (decayOf (s), own ? s.release : s.decay, s) : Tuning::cutRate, -full * sinkOf (s), left);

                if (level <= 0.0)
                    stage = Stage::off;
            }

            const double y = shape (s, full);

            if (! (s.stepped && s.kind == Kind::ramp))
                return held = y;

            sinceStep += seconds;

            if (sinceStep >= Tuning::stepSeconds)
            {
                sinceStep = std::fmod (sinceStep, Tuning::stepSeconds);
                held = y;
            }

            return held;
        }

    private:
        enum class Stage { off, attack, decay, release };

        static bool forLevel (const Settings& s) { return s.kind == Kind::overshoot && s.use == Use::level; }

        static double sinkOf (const Settings& s)
        {
            const double a = s.kind == Kind::charge ? Tuning::chargeSink : s.kind == Kind::ramp ? Tuning::rampSink
                           : forLevel (s) ? Tuning::levelSink : Tuning::overshootSink;
            return a / (1.0 - a);
        }

        static const Tuning::Law& decayOf (const Settings& s)
        {
            return s.kind == Kind::charge ? Tuning::chargeDecay : s.kind == Kind::ramp ? Tuning::rampDecay
                 : forLevel (s) ? Tuning::levelDecay : Tuning::overshootDecay;
        }

        double rate (const Tuning::Law& law, double knob, const Settings& s) const
        {
            return std::exp (law.top - law.slope * (knob - s.keyFollow * Tuning::keyKnob * (note - Tuning::keyCentre))) + law.leak;
        }

        void fall (double perSecond, double target, double seconds)
        {
            level = target + (level - target) * std::exp (-perSecond * seconds);
        }

        // The attack of overshoot for the level, phase 0 ... 1
        static double swell (double x, double full)
        {
            using T = Tuning;

            if (x <= 0.0 || full <= 0.0)
                return 0.0;

            const double a = T::late * full * full * x / std::pow (T::lateEnd - x, T::latePower);
            const double b = T::early * std::pow (full, T::earlyVelocity) * (1.0 - std::exp (-T::earlyRate * x));
            return std::pow (std::pow (a, -T::blend) + std::pow (b, -T::blend), -1.0 / T::blend);
        }

        // Goes up; returns the seconds left for the decay when the top comes within the step
        double rise (const Settings& s, double full, double seconds)
        {
            const double sink = sinkOf (s);

            if (fresh)
            {
                fresh = false;
                phase = from = std::clamp (level, 0.0, 1.0);   // of overshoot: a high start shortens the attack

                if (level <= 0.0)
                    level = -full * sink;
            }

            if (s.kind == Kind::overshoot)
            {
                const double perSecond = rate (Tuning::overshootAttack, s.attack, s), before = phase;
                const double end = 1.0 + Tuning::overshootLate * perSecond;
                phase = std::min (end, phase + perSecond * seconds);

                if (forLevel (s))
                    level = from + swell (std::min (phase, 1.0) - from, full);
                else
                    level += full * (1.0 + sink) * Tuning::overshootTop * (phase - before);

                if (phase < end)
                    return 0.0;

                if (forLevel (s))
                    level = std::min (level, Tuning::levelTop);

                stage = Stage::decay;
                return std::max (0.0, seconds - (end - before) / perSecond);
            }

            const double before = level;

            if (before < full)
            {
                if (s.kind == Kind::charge)
                    fall (rate (Tuning::chargeAttack, s.attack, s), full * (Tuning::chargeTarget * (1.0 + sink) - sink), seconds);
                else
                    level += full * (1.0 + sink) * rate (Tuning::rampAttack, s.attack, s) * seconds;

                if (level < full)
                    return 0.0;

                seconds *= (level - full) / (level - before);
                level = full;
            }

            stage = Stage::decay;
            return seconds;
        }

        double shape (const Settings& s, double full) const
        {
            if (level <= 0.0)
                return 0.0;

            if (forLevel (s))
                return std::min (1.0, Tuning::levelGain * std::tanh (Tuning::levelDrive * level));

            if (s.kind != Kind::ramp || ! s.rounded || level >= full)
                return level;

            const double z = 2.0 * level / full - 1.0, q = z * z;
            const auto& c = Tuning::round;
            return std::max (0.0, full * (0.5 + 0.5 * z * (c[0] + q * (c[1] + q * (c[2] + q * c[3])))));
        }

        Stage stage = Stage::off;
        double level = 0.0, phase = 0.0, from = 0.0, note = Tuning::keyCentre, touch = 1.0, held = 0.0, sinceStep = 0.0;
        bool fresh = false;
    };
}
