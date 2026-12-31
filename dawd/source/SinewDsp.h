#pragma once

// The physical modeling synth "Sinew", without engine or JUCE code: three
// modules of the modular synth engine (ModularDsp.h) and their rack.
//
// Strike is a short push (a pick, a mallet), Breath a steady one (a bow, a
// blow). Body is what they set in motion:
//   String    two waves run to and fro between bridge and nut. A round trip is
//             a period; every trip loses a little, high partials more, and a
//             stiff string lets the high ones run ahead.
//   Tube      the same loop with a reed in it. Where the reed sits decides the
//             bore: in the middle a cylinder (odd partials), near the end a
//             cone (all of them).
//   Membrane  the first modes of a round skin, each a ringing resonator, with
//             the shape of the Bessel functions. Stiffness turns it into a plate.
//
// A bow and a reed are one law: they push by the difference between their own
// motion and that of the body, and let go when it gets too large. The push
// never gives back more than it takes, so the loops stay bounded.

#include "ModularDsp.h"

namespace dawd::sinew
{
    using modular::full;

    struct Tuning
    {
        static constexpr double lossHz = 5000.0;        // Damping counts here
        static constexpr double leastLoss = 0.3, lossOctaves = 13.0;   // 1/s at Damping 0, and up to 100 %
        static constexpr double openLoss = 60.0, bowLoss = 100.0;      // more by the open end of a tube, by a bow
        static constexpr double skinLoss = 20.0;        // times as much in a skin
        static constexpr double stiffest = 0.02;        // f(n) = n f sqrt (1 + this n^2) at Shape 100 %
        static constexpr double lowestHz = 12.0, topHz = 10000.0, fadeHz = 8000.0;      // a body tuned above is silent
        static constexpr double moveSeconds = 0.002;    // a new pitch or place is reached this smoothly
        static constexpr double softestMs = 6.0, hardestMs = 0.12;     // length of a strike on C4
        static constexpr double strikeHeight = 4.0;     // of a full oscillator, for a strike of 100 samples
        static constexpr double knee = 2.0 * full, most = 4.0 * full;  // no output gets higher
    };

    inline double softLimit (double x)
    {
        const double a = std::abs (x);

        if (a <= Tuning::knee)
            return x;

        const double room = Tuning::most - Tuning::knee;
        return std::copysign (Tuning::knee + room * rung::limit ((a - Tuning::knee) / room), x);
    }

    //==========================================================================
    // One push per key: a smooth bump, or noise that dies away, or both
    class StrikeModule : public modular::Module
    {
    public:
        struct Knob { enum { level, hardness, grit, length, velocity }; };

        void prepare (double, uint32_t seed) override { random.s = seed; }
        void reset() override { at = width = 0.0; noise = last = 0.0; }
        void start (double v) override { velocity = v; begin = true; }

        void control (const double* p, const modular::Context& c) override
        {
            if (! begin)
                return;

            // softer hits are quieter and duller
            begin = false;
            const double soft = p[Knob::velocity] / 100.0 * (1.0 - velocity);
            const double hard = std::clamp (p[Knob::hardness] / 100.0 - 0.5 * soft, 0.0, 1.0);
            const double ms = Tuning::softestMs * std::pow (Tuning::hardestMs / Tuning::softestMs, hard) * std::exp2 ((60.0 - c.note) / 24.0);
            const double height = Tuning::strikeHeight * full * p[Knob::level] / 100.0 * (1.0 - soft) * (1.0 - soft);
            const double grit = p[Knob::grit] / 100.0;
            width = std::max (4.0, ms * c.rate / 1000.0);
            at = 0.0;
            bump = (1.0 - grit) * height * 100.0 / width;
            noise = 0.25 * grit * height;
            fade = std::exp (-4.6 / (p[Knob::length] / 1000.0 * c.rate));
            colour = std::min (1.0, 2.0 / std::sqrt (width));
        }

        void process (const double* const*, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
            {
                double y = 0.0;

                if (at < width)
                {
                    y = bump * (0.5 - 0.5 * std::cos (2.0 * rung::pi * at / width));
                    at += 1.0;
                }

                if (noise > 1.0e-7)
                {
                    last += colour * (random.next() - last);
                    y += noise * last / std::sqrt (colour);
                    noise *= fade;
                }

                out[i] = y;
            }
        }

    private:
        rung::Random random;
        double velocity = 1.0, at = 0.0, width = 0.0, bump = 0.0, noise = 0.0, fade = 0.0, colour = 1.0, last = 0.0;
        bool begin = false;
    };

    // The force of a bow or the pressure of a mouth, with an envelope and some
    // turbulence. Not a sound by itself: 1 full oscillator is a full blow
    class BreathModule : public modular::Module
    {
    public:
        struct Knob { enum { level, noise, attack, decay, sustain, release, velocity }; };

        void prepare (double, uint32_t seed) override { random.s = seed; }
        void reset() override { env.kill(); level = last = 0.0; }
        void start (double v) override { velocity = v; env.start(); }
        void stop() override { env.stop(); }

        void control (const double* p, const modular::Context& c) override
        {
            const double e = env.next ({ p[Knob::attack] / 1000.0, p[Knob::decay] / 1000.0, p[Knob::sustain] / 100.0, p[Knob::release] / 1000.0 }, c.rate / c.steps);
            const double goal = full * p[Knob::level] / 100.0 * e * (1.0 - p[Knob::velocity] / 100.0 * (1.0 - velocity));
            slide = (goal - level) / c.steps;
            noise = 1.5 * p[Knob::noise] / 100.0;
            colour = 1.0 - std::exp (-2.0 * rung::pi * 3000.0 / c.rate);
        }

        void process (const double* const*, double* out, int n) override
        {
            for (int i = 0; i < n; ++i)
            {
                level += slide;
                last += colour * (random.next() - last);
                out[i] = level * (1.0 + noise * last);
            }
        }

    private:
        rung::Envelope env;
        rung::Random random;
        double velocity = 1.0, level = 0.0, slide = 0.0, noise = 0.0, colour = 1.0, last = 0.0;
    };

    //==========================================================================
    enum class Model { string, tube, membrane };

    // What a bow or a reed adds to both waves that pass it. x: the difference
    // between its motion and that of the body, by its own motion
    struct Grip
    {
        // A bow holds what it touches until that takes more than `most`; then
        // it slides, with little friction, until the two are almost as fast
        // as each other again
        double bow (double x, double most)
        {
            const double sliding = slip * most;

            if (std::abs (x) > most)
                slides = true;
            else if (std::abs (x) <= again)
                slides = false;

            return slides ? std::clamp (x, -sliding, sliding) : x;
        }

        static constexpr double least = 1.2;   // enough to take along a body at rest
        static constexpr double slip = 0.05, again = 1.02;
        bool slides = false;

        // A bow on a skin, which gives way in many places: the push rises with
        // the difference and falls again behind the top of the curve
        static double rub (double x, double hold)
        {
            return 0.2 * std::exp2 (hold) * 2.856 * x * std::exp (-1.5 * x * x);
        }

        // Air through a reed: half open at rest, closed by the pressure in front
        // of it. The reed is heavy, it follows the slower part of x (bent)
        static double reed (double x, double bent, double hold) { return x * std::clamp (0.5 - (0.25 + 0.15 * hold) * bent, 0.0, 0.5); }
    };

    // A delay read between its samples (cubic)
    class Line
    {
    public:
        void prepare (double longest)
        {
            size = 64;

            while (size < longest + 4.0)
                size *= 2;

            data.assign ((size_t) size, 0.0f);
            at = 0;
        }

        void clear() { std::fill (data.begin(), data.end(), 0.0f); }

        void write (double x)
        {
            data[(size_t) at] = (float) x;
            at = (at + 1) & (size - 1);
        }

        // What was written `delay` samples ago, 2 or more; 1 is the last one
        double read (double delay) const
        {
            const int whole = (int) delay;
            const double t = delay - whole;
            const int i = at - whole;
            const double a = data[(size_t) ((i + 1) & (size - 1))], b = data[(size_t) (i & (size - 1))];
            const double c = data[(size_t) ((i - 1) & (size - 1))], d = data[(size_t) ((i - 2) & (size - 1))];
            const double t1 = t + 1.0, t2 = t - 1.0, t3 = t - 2.0;
            return -a * t * t2 * t3 / 6.0 + b * t1 * t2 * t3 / 2.0 - c * t1 * t * t3 / 2.0 + d * t1 * t * t2 / 6.0;
        }

    private:
        std::vector<float> data;
        int size = 0, at = 0;
    };

    // Set of the knobs of a body, in units of the models
    struct Setting
    {
        Model model = Model::string;
        double hz = 220.0, rate = 88200.0;
        double decay = 2.0;    // seconds until the lowest partial is 40 dB down
        double loss = 1.0;     // 1/s more at Tuning::lossHz, with the square of the frequency
        double place = 0.5, shape = 0.0, hold = 0.5;   // 0 ... 1
    };

    // String and tube
    class Loop
    {
    public:
        void prepare (double rate)
        {
            const double longest = rate / Tuning::lowestHz;
            bridge.prepare (0.5 * longest);
            nut.prepare (longest);
            heard.prepare (0.5 * longest);
        }

        void reset()
        {
            bridge.clear();
            nut.clear();
            heard.clear();
            passes = {};
            low = reed = 0.0;
            grip.slides = false;
            fresh = true;
        }

        void set (const Setting& s, int steps)
        {
            tube = s.model == Model::tube;
            hold = s.model == Model::tube ? s.hold : std::pow (s.hold, 0.4);   // a light bow whistles on a partial

            if (! driven)
                touched = 0.0;

            driven = false;
            const double period = s.rate / s.hz, w = 2.0 * rung::pi / period;

            // Loss: a one-pole low pass, its curve set at lossHz
            const double loss = tube ? Tuning::openLoss + 4.0 * s.loss : s.loss + touched * Tuning::bowLoss;   // an open end lets the high ones out, a bow damps
            const double at = std::sin (rung::pi * Tuning::lossHz / s.rate);
            const double q = std::expm1 (std::min (12.0, 2.0 * loss / s.hz)) / (at * at), m = 1.0 + 2.0 / q;
            const double most = 0.2 * period;
            const double sine = std::sin (0.5 * w);

            // but never so much that the lowest partial dies before its time:
            // the gain, which makes up for the filter there, has to stay below 1
            const double trip = std::exp (-(4.6 / s.decay + (tube ? 0.0 : touched)) / s.hz), least = trip / mostGain;
            const double k = std::max (1.0e-6, 1.0 - least * least), g = 4.0 * sine * sine * least * least;
            const double leastDc = (std::sqrt (g * g + 4.0 * k * g) - g) / (2.0 * k);
            const double pole = std::min ({ m - std::sqrt (m * m - 1.0), most / (1.0 + most), 1.0 - leastDc });
            const double dc = 1.0 - pole;
            const double atPitch = dc / std::sqrt (dc * dc + 4.0 * pole * sine * sine);
            const double goalGain = std::min (mostGain, trip / atPitch);

            // Stiffness: all-pass filters that hold the low partials back
            const double stiff = tube ? 0.0 : s.shape;

            if (fresh || std::abs (s.hz / solvedHz - 1.0) > 0.003 || stiff != solvedStiff || std::abs (pole - solvedPole) > 0.002)
            {
                solvedHz = s.hz;
                solvedStiff = stiff;
                solvedPole = pole;
                solvedBend = solveBend (period, stiff, pole);
            }

            // What the filters delay at the pitch is taken off the line
            const double filters = ((stiff > 0.0 ? count * passPhase (w, solvedBend) : 0.0) + polePhase (w, pole)) / w;
            double share = tube ? 0.5 - 0.36 * s.shape : 0.02 + 0.48 * s.place;
            const double goalBridge = std::clamp (share * period, 2.0, std::max (2.0, period - filters - 2.0));
            const double goalNut = std::max (2.0, period - filters - goalBridge);
            const double goalHeard = std::max (2.0, (0.1 + 0.4 * s.place) * period);
            // a bow near the bridge makes larger waves
            const double goalSpeed = (tube ? 0.25 : bowSpeed) * 2.0 * goalBridge / period;
            // level of the lowest partial: a push of area 1 on every length
            const double goalPush = (tube ? 0.14 : 0.21) * std::sqrt (period / 200.0);
            const double goalLevel = tube ? 0.75 / std::sin (rung::pi * goalHeard / period) : 1.0;

            const double move = fresh ? 1.0 : 1.0 - std::exp (-steps / (Tuning::moveSeconds * s.rate));
            const auto slide = [&] (Slide& v, double goal)
            {
                if (fresh)
                    v.now = goal;

                v.step = (goal - v.now) * move / steps;
            };

            slide (bridgeLength, goalBridge);
            slide (nutLength, goalNut);
            slide (heardLength, goalHeard);
            slide (a, pole);
            slide (bend, solvedBend);
            slide (gain, goalGain);
            slide (speed, goalSpeed);
            slide (push, goalPush);
            slide (level, goalLevel);
            stiffNow = stiff > 0.0;
            reedSpeed = 1.0 - std::exp (-w * 25.0);
            fresh = false;
        }

        // in: strike or sound; drive: breath or bow, both 1 for a full one
        double process (double in, double drive)
        {
            const double fromBridge = -bridge.read (bridgeLength.next());
            double y = nut.read (nutLength.next());
            const double b = bend.next();

            if (stiffNow)
                for (auto& p : passes)
                {
                    // (z^-1 - b) / (1 - b z^-1)
                    const double held = y + b * p, v = p - b * held;
                    p = held;
                    y = v;
                }

            const double pole = a.next();
            low = y + pole * (low - y);
            const double fromNut = -gain.next() * low;

            double s = in * push.next();
            const double v = speed.next();

            if (drive != 0.0)
            {
                // a bow that is lifted leaves the string alone
                const double own = std::abs (drive) * v, x = (drive * v - (fromBridge + fromNut)) / own, contact = std::min (1.0, 20.0 * std::abs (drive));

                touched = contact;
                driven = true;

                if (tube)
                {
                    const double strong = 0.8 + 0.35 * std::min (1.0, std::abs (drive));
                    reed += reedSpeed * (std::clamp (x, -20.0, 20.0) - reed);
                    s += contact * own * Grip::reed (x, strong * reed, hold);
                }
                else
                {
                    s += contact * own * grip.bow (x, Grip::least * std::pow (1.0 / Grip::least / std::min (v / bowSpeed, 0.7), hold));
                }
            }

            bridge.write (fromNut + s);
            nut.write (fromBridge + s);
            const double out = -fromBridge;
            const double l = level.next(), h = heardLength.next();

            if (! tube)
                return l * out;

            // the wave and its reflection, at the place of the ear
            const double y2 = l * (out - heard.read (h));
            heard.write (out);
            return y2;
        }

    private:
        static constexpr int count = 8;
        static constexpr double mostGain = 0.99999, bowSpeed = 0.3;

        struct Slide
        {
            double now = 0.0, step = 0.0;
            double next() { return now += step; }
        };

        static double passPhase (double w, double b) { return w + 2.0 * std::atan2 (b * std::sin (w), 1.0 - b * std::cos (w)); }
        static double polePhase (double w, double a) { return std::atan2 (a * std::sin (w), 1.0 - a * std::cos (w)); }

        // The all-passes that put one high partial where a stiff string has it
        static double solveBend (double period, double stiff, double pole)
        {
            if (stiff <= 0.0)
                return 0.0;

            const double w = 2.0 * rung::pi / period, B = Tuning::stiffest * stiff * stiff;
            const double n = std::clamp (std::floor (period / 18.0), 2.0, 12.0);
            const double high = std::min (0.9 * rung::pi, n * w * std::sqrt ((1.0 + B * n * n) / (1.0 + B)));
            const double room = 0.4 * period / count, most = std::clamp ((room - 1.0) / (room + 1.0), 0.0, 0.95);
            const auto phase = [&] (double b)
            {
                const double line = period - (count * passPhase (w, b) + polePhase (w, pole)) / w;
                return high * line + count * passPhase (high, b) + polePhase (high, pole) - 2.0 * rung::pi * n;
            };

            double from = 0.0, to = most;

            if (phase (to) > 0.0)
                return to;

            for (int i = 0; i < 18; ++i)
            {
                const double middle = 0.5 * (from + to);
                (phase (middle) > 0.0 ? from : to) = middle;
            }

            return 0.5 * (from + to);
        }

        Line bridge, nut, heard;
        Grip grip;
        std::array<double, count> passes {};
        Slide bridgeLength, nutLength, heardLength, a, bend, gain, speed, push, level;
        double low = 0.0, hold = 0.5, reed = 0.0, reedSpeed = 1.0;
        double solvedHz = 0.0, solvedStiff = 0.0, solvedPole = 0.0, solvedBend = 0.0;
        double touched = 0.0;   // by the bow
        bool driven = false, tube = false, stiffNow = false, fresh = true;
    };

    // The modes of a round skin, lowest first
    struct Modes
    {
        static constexpr int count = 40, places = 65;
        std::array<double, count> ratio;                            // zero of the Bessel function, the lowest is 1
        std::array<std::array<double, places>, count> shape;        // by the way from the rim to the middle
        std::array<double, count> ear;                              // heard off the middle

        static const Modes& get()
        {
            static const Modes m;
            return m;
        }

    private:
        Modes()
        {
            struct Zero { int order; double at; };
            std::vector<Zero> zeros;

            for (int order = 0; order < 20; ++order)
                for (double x = order + 0.5; x < 20.0; x += 0.05)
                {
                    double from = x, to = x + 0.05;

                    if (std::cyl_bessel_j (order, from) * std::cyl_bessel_j (order, to) >= 0.0)
                        continue;

                    for (int i = 0; i < 40; ++i)
                    {
                        const double middle = 0.5 * (from + to);
                        (std::cyl_bessel_j (order, from) * std::cyl_bessel_j (order, middle) > 0.0 ? from : to) = middle;
                    }

                    zeros.push_back ({ order, from });
                }

            std::sort (zeros.begin(), zeros.end(), [] (auto& a, auto& b) { return a.at < b.at; });

            for (size_t i = 0; i < (size_t) count; ++i)
            {
                const auto& z = zeros[i];
                const double norm = std::abs (std::cyl_bessel_j (z.order + 1, z.at)) * (z.order == 0 ? 1.0 : std::sqrt (0.5));
                ratio[i] = z.at / zeros[0].at;
                ear[i] = std::cyl_bessel_j (z.order, 0.45 * z.at) * std::cos (0.7 * z.order) / norm;

                for (size_t p = 0; p < (size_t) places; ++p)
                    shape[i][p] = std::cyl_bessel_j (z.order, (1.0 - (double) p / (places - 1)) * z.at) / norm;
            }

            // the lowest mode, struck in the middle, is 1
            const double unit = ear[0] * shape[0][places - 1], root = std::sqrt (unit);

            for (size_t i = 0; i < (size_t) count; ++i)
            {
                ear[i] /= root;

                for (auto& s : shape[i])
                    s /= root;
            }
        }
    };

    class Skin
    {
    public:
        void reset()
        {
            re.fill (Four {});
            im.fill (Four {});
            under = 0.0;
            fresh = true;
        }

        void set (const Setting& s, int steps)
        {
            hold = s.hold;

            if (! fresh && std::abs (s.hz / hz - 1.0) < 0.0002 && s.decay == decay && s.loss == loss && s.place == place && s.shape == shape)
            {
                moving = false;
                return;
            }

            hz = s.hz;
            decay = s.decay;
            loss = s.loss;
            place = s.place;
            shape = s.shape;
            const auto& modes = Modes::get();
            const double where = (0.06 + 0.94 * place) * (Modes::places - 1);
            const size_t p = std::min ((size_t) where, (size_t) Modes::places - 2);
            const double t = where - (double) p;
            const auto lossAt = [&] (double f) { return Tuning::skinLoss * loss * (f / Tuning::lossHz) * (f / Tuning::lossHz); };
            const double least = std::max (0.02, 4.6 / decay - lossAt (hz));
            double sum = 0.0;

            for (size_t i = 0; i < n; ++i)
            {
                const size_t g = i / 4, l = i % 4;

                // tension pulls with k, stiffness with k^2: the ratios spread from a skin to a plate
                const double k = modes.ratio[i], f = hz * k * std::sqrt (1.0 + shape * shape * (k * k - 1.0));
                const double r = std::exp (-(least + lossAt (f)) / s.rate), w = 2.0 * rung::pi * std::min (f / s.rate, 0.5);
                turnRe[g][l] = (float) (r * std::cos (w));
                turnIm[g][l] = (float) (r * std::sin (w));
                ear[g][l] = (float) modes.ear[i];
                const double heard = std::clamp ((18000.0 - f) / 4000.0, 0.0, 1.0);
                const double goal = heard * (modes.shape[i][p] + t * (modes.shape[i][p + 1] - modes.shape[i][p]));
                wide[g][l] = (float) (1.0 / (k * k));   // a bow is too wide for short waves
                sum += goal * goal / (k * k * k * k);

                if (fresh)
                {
                    hit[g][l] = (float) goal;
                    grab[g][l] = hit[g][l] * wide[g][l];
                }

                hitStep[g][l] = (float) ((goal - hit[g][l]) / steps);
            }

            // the bow may turn round at most half of the motion under it in one sample
            const double lowest = hit[0][0] + steps * hitStep[0][0];
            touch = std::min (0.5 / std::max (sum, 1.0e-6), 0.006 * s.hz / 220.0 / std::max (lowest * lowest, 1.0e-3));
            moving = ! fresh;
            fresh = false;
        }

        double process (double in, double drive)
        {
            const auto s = (float) (in * push);
            float bowed = 0.0f;

            if (drive != 0.0)
            {
                const double speed = 0.3 * drive * hit[0][0], x = speed - under, own = std::abs (speed) + 1.0e-9, contact = std::min (1.0, 20.0 * std::abs (drive));
                bowed = (float) (contact * touch * own * Grip::rub (x / own, hold));
            }

            if (moving)
                for (size_t i = 0; i < groups; ++i)
                {
                    hit[i] += hitStep[i];
                    grab[i] = hit[i] * wide[i];
                }

            Four sum {}, sumUnder {};

            for (size_t i = 0; i < groups; ++i)
            {
                const Four a = re[i] + s * hit[i] + bowed * grab[i], b = im[i];
                const Four x = a * turnRe[i] - b * turnIm[i];
                re[i] = x;
                im[i] = a * turnIm[i] + b * turnRe[i];
                sum += ear[i] * x;
                sumUnder += grab[i] * x;
            }

            under = sumUnder[0] + sumUnder[1] + sumUnder[2] + sumUnder[3];
            return sum[0] + sum[1] + sum[2] + sum[3];
        }

    private:
        // four modes at once, whatever the compiler makes of a loop
        typedef float Four __attribute__ ((vector_size (16)));
        static constexpr size_t n = (size_t) Modes::count, groups = n / 4;
        static_assert (n % 4 == 0);
        using Row = std::array<Four, groups>;
        static constexpr double push = 0.0018;
        Row re {}, im {}, turnRe {}, turnIm {}, hit {}, hitStep {}, wide {}, grab {}, ear {};
        double hz = 0.0, decay = 0.0, loss = 0.0, place = 0.0, shape = 0.0, hold = 0.5, touch = 0.0, under = 0.0;
        bool fresh = true, moving = false;
    };

    class BodyModule : public modular::Module
    {
    public:
        struct Knob { enum { model, pitch, decay, damping, place, shape, grip, level }; };

        void prepare (double rate, uint32_t seed) override
        {
            loop.prepare (rate);
            Modes::get();   // computed here, not on the audio thread
            random.s = seed;
            spread = random.next();
            slow = drift = 0.0;
            cut.set (15.0, rate);
        }

        void reset() override { silent = true; level = 0.0; quiet(); }

        void control (const double* p, const modular::Context& c) override
        {
            const double seconds = c.steps / c.rate, w = c.wander * c.wander;
            slow += -slow * seconds / 0.3 + random.next() * std::sqrt (seconds) * 5.5;
            drift += (slow - drift) * std::min (1.0, seconds / 0.03);
            Setting s;
            const double hz = rung::midiHz (c.note + p[Knob::pitch] + w * (0.25 * spread + 0.012 * drift));
            s.model = (Model) (int) p[Knob::model];
            s.hz = std::clamp (hz, Tuning::lowestHz, Tuning::topHz);
            s.rate = c.rate;
            s.decay = p[Knob::decay] / 1000.0;
            s.loss = Tuning::leastLoss * std::exp2 (Tuning::lossOctaves * p[Knob::damping] / 100.0);
            s.place = p[Knob::place] / 100.0;
            s.shape = p[Knob::shape] / 100.0;
            s.hold = p[Knob::grip] / 100.0;
            const double goal = p[Knob::level] / 100.0 * std::clamp ((Tuning::topHz - hz) / (Tuning::topHz - Tuning::fadeHz), 0.0, 1.0);

            // turned down it costs nothing
            const bool off = goal == 0.0 && level < 1.0e-6;

            if (off || s.model != model)
                quiet();

            if (silent)
                level = goal;

            silent = off;
            model = s.model;
            slide = (goal - level) / c.steps;

            if (silent)
                return;

            if (model == Model::membrane)
                skin.set (s, c.steps);
            else
                loop.set (s, c.steps);
        }

        void process (const double* const* in, double* out, int n) override
        {
            if (silent)
            {
                std::fill (out, out + n, 0.0);
                return;
            }

            clean = false;

            for (int i = 0; i < n; ++i)
            {
                level += slide;
                const double x = in[0] == nullptr ? 0.0 : in[0][i], drive = in[1] == nullptr ? 0.0 : in[1][i] / full;
                const double y = model == Model::membrane ? skin.process (x, drive) : loop.process (x, drive);
                out[i] = level * softLimit (cut.process (y));
            }
        }

    private:
        void quiet()
        {
            if (clean)
                return;

            loop.reset();
            skin.reset();
            cut.reset();
            clean = true;
        }

        Loop loop;
        Skin skin;
        rung::LowCut cut;
        rung::Random random;
        Model model = Model::string;
        double spread = 0.0, slow = 0.0, drift = 0.0, level = 0.0, slide = 0.0;
        bool silent = true, clean = false;
    };

    //==========================================================================
    inline modular::Kind strikeKind()
    {
        using namespace modular;
        return { "Strike", { percent ("Level", "Level", 100.0), percent ("Hardness", "Hardness", 55.0), percent ("Grit", "Grit", 10.0),
                             { "Length", "Length", "ms", 1.0, 2000.0, 15.0, 60.0 }, percent ("Velocity", "Velocity", 60.0) },
                 {}, true, false, make<StrikeModule>() };
    }

    inline modular::Kind breathKind()
    {
        using namespace modular;
        return { "Breath", { percent ("Level", "Level", 0.0), percent ("Noise", "Noise", 10.0), milliseconds ("Attack", "Attack", 60.0), milliseconds ("Decay", "Decay", 400.0),
                             percent ("Sustain", "Sustain", 100.0), milliseconds ("Release", "Release", 80.0), percent ("Velocity", "Velocity", 30.0) },
                 {}, true, false, make<BreathModule>() };
    }

    inline modular::Kind bodyKind()
    {
        using namespace modular;
        return { "Body", { choice ("Model", "Model", { "String", "Tube", "Membrane" }), { "Pitch", "Pitch", "st", -36.0, 36.0, 0.0, 0.0, 2 },
                           { "Decay", "Decay", "ms", 20.0, 30000.0, 3000.0, 1500.0 }, percent ("Damping", "Damping", 35.0), percent ("Place", "Place", 25.0),
                           percent ("Shape", "Shape", 0.0), percent ("Grip", "Grip", 50.0), percent ("Level", "Level", 0.0) },
                 { "", "Drive" }, true, false, make<BodyModule>() };
    }

    // Both bodies are struck and blown; the second one is turned down
    inline modular::Rack sinewRack()
    {
        using namespace modular;
        Rack r;
        r.slots.push_back ({ strikeKind(), "strike", "Strike", "Strike ", "" });
        r.slots.push_back ({ breathKind(), "breath", "Breath", "Breath ", "" });

        for (std::string n : { "1", "2" })
        {
            r.slots.push_back ({ bodyKind(), "body" + n, "Body " + n, "", " " + n });
            r.cables.push_back ({ "Strike", "Body " + n });
            r.cables.push_back ({ "Breath", "Body " + n + " Drive" });
            r.cables.push_back ({ "Body " + n, "Amp" });
        }

        r.slots[2].kind.params[BodyModule::Knob::level].start = 100.0;

        for (std::string n : { "1", "2" })
            r.slots.push_back ({ lfoKind(), "lfo" + n, "LFO " + n, "LFO ", " " + n });

        for (std::string n : { "1", "2" })
            r.slots.push_back ({ envelopeKind(), "env" + n, "Env " + n, "Env ", " " + n });

        // the bodies die away by themselves; letting go of the key damps them
        auto amp = ampKind();
        amp.params[0].start = 0.5;
        amp.params[2].start = 100.0;
        amp.params[3].start = 300.0;
        amp.params[4].start = 0.0;
        r.slots.push_back ({ std::move (amp), "amp", "Amp", "Amp ", "" });
        r = std::move (r).finish();
        r.params[Global::wander].spec.start = 0.0;   // two bodies stay in tune with each other
        return r;
    }
}
