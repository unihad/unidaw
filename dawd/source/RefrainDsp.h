#pragma once

// Signal path of the built-in "Refrain" (echo in 31 machines) without engine
// or JUCE dependencies (the plugin in Refrain.cpp wraps it; an offline
// harness can run it on raw samples).
//
//   in -> Push -> + -> Thin -> Drive, front filter -> level control -> curve -> clip -> back filter -> Dark -> (diffuser) -> line 1 --+--> out
//                 ^                                                                                                                   |    |
//                 +---- / lift <- Repeats <-- line 2 <-- Dark, way filter <-- Repeats <-----------------------------------------------+    +-- out
//
//   out -> outer filter, Dark -> Level -> Blend with the untouched input
//
// Two lines in series make the repeats: the odd ones leave line 1, the even
// ones line 2. Only the way into line 1 goes through the machine, so it
// colours every second repeat once more. Single and Dual run left and right
// on their own and pull the two lines apart by a few ms, left against right;
// Bounce puts line 1 left and line 2 right; Rhythm reads several taps from
// line 1 and repeats them after one bar. What comes back is divided by what
// Drive adds to a quiet signal (lift): Drive makes the echoes louder, not
// longer.
//
// A machine is one record of numbers (Style, in RefrainStyles.h): filters,
// level control, curve, the laws of Thin and Dark, diffuser, and how its
// delay wanders. The wandering starts the same way in every render.
// The machine runs at twice the sample rate; the lines make up for the
// latency of that, so the plugin has none.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "FilterCore.h"

namespace dawd::refrain
{
    constexpr double pi = 3.14159265358979323846;

    inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }

    // One filter; the shelves are first order
    struct Eq
    {
        enum Kind { highPass1, highPass2, lowShelf, highShelf, bell, lowPass2 };

        Kind kind;
        double hz, db, q;
    };

    // dB for Drive 0, 2, 4 .. 24
    using DriveLaw = std::array<double, 13>;

    // Gain that follows the level: (1 + (v / from) ^ bend) ^ (-amount / bend)
    struct Control { double from, bend, amount, tilt, attackMs, releaseMs; };

    // Straight up to `straight`, then bent towards `straight + room`; even adds u^2
    struct Curve { double straight, room, bend, even, evenLimit, clip, clipBend, clipTilt; };

    // Shelf a cut knob puts in at these settings: corner and depth; order 2 = twice in a row with half the depth
    constexpr std::array<double, 6> cutAt { 0.08, 0.15, 0.25, 0.5, 0.75, 1.0 };
    struct CutLaw { int order; std::array<double, cutAt.size()> hz, db; };

    struct Diffuser
    {
        enum Kind { none, row, nestedRow, nested };

        Kind kind;
        double amount;
        std::array<double, 2> startMs;                      // the line is this much shorter, left and right
        std::array<std::array<double, 4>, 2> ms;
    };

    struct Wow
    {
        enum Kind { none, sine, triangle, random };

        Kind kind;
        double depthMs, speed;      // sine and triangle: Hz; random: ms per second
        double link;                // right follows left: 1 the same, 0 on its own, -1 turned over
        double turn;                // sine and triangle: right is this much of a turn ahead
        double rightSpeed;          // speed of the right side against the left
    };

    // A loop that rings on wears itself out: the wear grows by itself, `grow` per second for each unit of the
    // repeats' level, from a `seed`, takes its share off every repeat (at 1 the loop is silent) and heals in
    // `healSeconds`. Quiet repeats heal faster than they wear, loud ones run away after a few seconds.
    struct Wear { double grow, seed, healSeconds; };

    struct Style
    {
        const char* name;
        std::vector<Eq> front;
        DriveLaw drive, lift;       // gain into the curve / of the whole machine for a quiet signal (the repeats do not get it)
        Control control;
        Curve curve;
        double backDb;
        std::vector<Eq> back;
        double wayDb;
        std::vector<Eq> way;        // between the lines
        double wayUntil;            // above 0: the filter also sits in the way back, and Dark takes both out again up to this setting
        double outDb;
        std::vector<Eq> out;        // outside the repeats
        double loopTop;             // what comes back is held below this
        CutLaw lowCut;              // Thin; of two shelves one sits in front of the repeats, the other in them
        CutLaw highCut, highSecond; // Dark in line 1 and in line 2
        CutLaw highOut;             // what Dark does outside the lines
        Diffuser diffuser;
        Wow wow;
        double keyBack = 1.0;       // share of the repeats the level control hears: below 1 it squeezes the input more than the loop
        std::vector<Eq> loop {};    // only on the way back: what a repeat loses or gains on each turn besides the machine (fit on the self-oscillation)
        Wear wear {};
        double loopFrom = 0.0;      // above 0: `loop` works only on loud repeats, share v^2 / (1 + v^2) with v = level / loopFrom
    };

    const std::vector<Style>& styles();     // RefrainStyles.h

    constexpr double maxTimeMs = 15000.0, maxLagMs = 4000.0;
    constexpr int maxSteps = 16;

    constexpr double offsetMs = 0.18;                                   // a repeat comes this much after Time
    constexpr double firstSpreadMs = 4.0, secondSpreadMs = 6.0;         // Single and Dual: odd repeats left early, even ones late; right the other way
    constexpr double glideSeconds = 0.5;                                // how fast a new time is reached
    constexpr double blockerHz = 15.0;                                  // takes the offset of an uneven curve out again (the back filters make up for it)
    constexpr double levelMs = 5.0;                                     // all other knobs
    constexpr double wearMs = 50.0;                                     // level of the repeats the wear follows

    enum class Mode { single, dual, bounce, rhythm };

    struct Settings
    {
        int style = 0;
        Mode mode = Mode::single;
        double time1Ms = 300.0, time2Ms = 300.0;
        double barMs = 2000.0;       // Rhythm: the pattern comes back after this
        double repeats = 0.3;        // 1 = every repeat about as loud as the one before
        bool scatter = false;
        double swing = 0.0;          // part of the time, -0.25 .. 0.25
        double lagMs = 0.0;          // all repeats later (or earlier)
        double driveDb = 0.0;        // 0 .. 24
        double lowCut = 0.0, highCut = 0.0;   // 0 .. 1
        int steps = 4;
        double fadeDb = 10.0;        // last step of the pattern against the first
        double inputDb = 0.0, outputDb = 0.0;
        double blend = 0.5;          // 0 dry .. 1 repeats, equal power
    };

    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0, s1 = 0.0, s2 = 0.0;

        double process (double x)
        {
            const double y = b0 * x + s1;
            s1 = b1 * x - a1 * y + s2;
            s2 = b2 * x - a2 * y;
            return y;
        }

        void reset() { s1 = s2 = 0.0; }

        // (n2 s^2 + n1 s + n0) / (d2 s^2 + d1 s + d0), s = 1 at the corner
        void set (double hz, double rate, double n2, double n1, double n0, double d2, double d1, double d0)
        {
            const double k = std::tan (pi * std::clamp (hz / rate, 1.0e-6, 0.49)), kk = k * k;
            const double a = d2 + d1 * k + d0 * kk;
            b0 = (n2 + n1 * k + n0 * kk) / a;
            b1 = 2.0 * (n0 * kk - n2) / a;
            b2 = (n2 - n1 * k + n0 * kk) / a;
            a1 = 2.0 * (d0 * kk - d2) / a;
            a2 = (d2 - d1 * k + d0 * kk) / a;
        }

        void set (const Eq& e, double rate)
        {
            const double g = dbToGain (e.db), r = std::sqrt (g);

            switch (e.kind)
            {
                case Eq::highPass1:  first (e.hz, rate, 1.0, 0.0); break;
                case Eq::highPass2:  set (e.hz, rate, 1.0, 0.0, 0.0, 1.0, 1.0 / e.q, 1.0); break;
                case Eq::lowShelf:   first (e.hz, rate, 1.0, g); break;
                case Eq::highShelf:  first (e.hz, rate, g, 1.0); break;
                case Eq::bell:       set (e.hz, rate, 1.0, r / e.q, 1.0, 1.0, 1.0 / (r * e.q), 1.0); break;
                case Eq::lowPass2:   set (e.hz, rate, 0.0, 0.0, 1.0, 1.0, 1.0 / e.q, 1.0); break;
            }
        }

        // (n1 s + n0) / (s + 1)
        void first (double hz, double rate, double n1, double n0)
        {
            const double k = std::tan (pi * std::clamp (hz / rate, 1.0e-6, 0.49)), a = 1.0 + k;
            b0 = (n1 + n0 * k) / a;
            b1 = (n0 * k - n1) / a;
            a1 = (k - 1.0) / a;
            b2 = a2 = 0.0;
        }
    };

    struct Chain
    {
        static constexpr int most = 20;
        std::array<Biquad, (size_t) most> sections;
        int count = 0;
        double gain = 1.0;

        void set (double db, const std::vector<Eq>& f, double rate)
        {
            gain = dbToGain (db);
            count = std::min (most, (int) f.size());

            for (int i = 0; i < count; ++i)
                sections[(size_t) i].set (f[(size_t) i], rate);
        }

        void reset()
        {
            for (auto& s : sections)
                s.reset();
        }

        double process (double x)
        {
            x *= gain;

            for (int i = 0; i < count; ++i)
                x = sections[(size_t) i].process (x);

            return x;
        }
    };

    // Thin or Dark
    class Cut
    {
    public:
        void set (const CutLaw& law, bool low, double amount, double rate)
        {
            const double p = std::clamp (amount, 0.0, 1.0);
            size_t i = 0;

            while (p > cutAt[i])
                ++i;

            const double start = i > 0 ? cutAt[i - 1] : 0.0, f = (p - start) / (cutAt[i] - start);
            const double from = i > 0 ? law.db[i - 1] : low ? law.db[0] : 0.0;     // Thin starts with the corner at 0 Hz, Dark with no depth
            const double hzFrom = i > 0 ? law.hz[i - 1] : law.hz[0] * (low ? 0.02 : 1.1);
            const double hz = hzFrom + f * (law.hz[i] - hzFrom);
            const double db = from + f * (law.db[i] - from);
            on = p > 0.0;
            twice = law.order > 1;
            const double g = dbToGain (twice ? 0.5 * db : db);

            for (auto& s : sections)
                s.first (hz, rate, low ? 1.0 : g, low ? g : 1.0);
        }

        void reset()
        {
            for (auto& s : sections)
                s.reset();
        }

        double process (double x) { return inside (before (x)); }

        // The two shelves on their own; a single one is `inside`
        double before (double x) { return on && twice ? sections[1].process (x) : x; }
        double inside (double x) { return on ? sections[0].process (x) : x; }

    private:
        std::array<Biquad, 2> sections;
        bool on = false, twice = false;
    };

    // Front filter, level control, curve, clip and back filter of one channel
    class Machine
    {
    public:
        void set (const Style& s, double sampleRate)
        {
            const double rate = 2.0 * sampleRate;
            front.set (0.0, s.front, rate);
            back.set (s.backDb, s.back, rate);
            blocker.first (blockerHz, rate, 1.0, 0.0);
            keyFront.set (0.0, s.front, rate);
            control = s.control;
            curve = s.curve;
            keyBack = s.keyBack;
            attack = 1.0 - std::exp (-1000.0 / (control.attackMs * rate));
            release = 1.0 - std::exp (-1000.0 / (control.releaseMs * rate));
        }

        void reset()
        {
            over.reset();
            overKey.reset();
            keyFront.reset();
            front.reset();
            back.reset();
            blocker.reset();
            gain = 1.0;
        }

        // repeats: the part of x that comes back from the lines (only read when keyBack is below 1)
        double process (double x, double repeats, double drive, double makeup)
        {
            const bool keyed = keyBack < 1.0 && control.amount > 0.001;
            int p = 0;

            if (keyed)
                overKey.process (x - (1.0 - keyBack) * repeats, [&] (double u) { key[(size_t) p++] = keyFront.process (u * drive); return 0.0; });

            p = 0;

            return over.process (x, [&] (double u) {
                u = front.process (u * drive);

                if (control.amount > 0.001)
                {
                    const double k = keyed ? key[(size_t) p++] : u;
                    const double v = std::abs (k) * (1.0 + (k < 0.0 ? -control.tilt : control.tilt));
                    const double to = power (1.0 + power (v / control.from, control.bend), -control.amount / control.bend);
                    gain += (to - gain) * (to < gain ? attack : release);
                    u *= gain;
                }

                const double a = std::abs (u), o = a - curve.straight;
                double y = std::copysign (o <= 0.0 ? a : curve.straight + o * soft (o / curve.room, curve.bend), u);

                if (curve.even != 0.0)
                    y += curve.even * u * u / (1.0 + a * a * curve.evenLimit * curve.evenLimit);

                y *= makeup;
                const double top = curve.clip * (1.0 + (y < 0.0 ? -curve.clipTilt : curve.clipTilt));
                y *= soft (std::abs (y) / top, curve.clipBend);
                return back.process (blocker.process (y));
            });
        }

    private:
        static double power (double x, double p) { return (double) std::pow ((float) x, (float) p); }

        // 1 / (1 + x ^ p) ^ (1 / p)
        static double soft (double x, double p)
        {
            if (x < 1.0e-3)
                return 1.0;

            if (x > 1.0e3)
                return 1.0 / x;

            const double t = power (x, p);
            return t < 1.0e-7 ? 1.0 : t > 1.0e7 ? 1.0 / x : power (1.0 + t, -1.0 / p);
        }

        filter::Oversampler over, overKey;
        Chain front, back, keyFront;
        std::array<double, 2> key {};
        double keyBack = 1.0;
        Biquad blocker;
        Control control {};
        Curve curve {};
        double attack = 1.0, release = 1.0, gain = 1.0;
    };

    // Delay line that is read between the samples (16 points)
    class Line
    {
    public:
        static constexpr int half = 8;

        void prepare (int length)
        {
            int size = 1;

            while (size < length + 4 * half)
                size *= 2;

            samples.assign ((size_t) size, 0.0f);
            mask = size - 1;
            pos = 0;
        }

        void reset() { std::fill (samples.begin(), samples.end(), 0.0f); }

        void write (double x)
        {
            pos = (pos + 1) & mask;
            samples[(size_t) pos] = (float) x;
        }

        // `delay` samples behind the last one written, at least `half`
        double read (double delay) const
        {
            delay = std::clamp (delay, (double) half, (double) (mask - 2 * half));
            const int whole = (int) delay;
            const double p = (delay - whole) * Kernel::fine;
            const int row = std::min ((int) p, Kernel::fine - 1);
            const float f = (float) (p - row);
            const auto& a = kernel().rows[(size_t) row];
            const auto& b = kernel().rows[(size_t) row + 1];
            float y = 0.0f;

            for (int i = 0; i < 2 * half; ++i)      // point i lies half - 1 - i samples behind `whole`
                y += (a[(size_t) i] + f * (b[(size_t) i] - a[(size_t) i])) * samples[(size_t) ((pos - whole + half - 1 - i) & mask)];

            return y;
        }

    private:
        struct Kernel
        {
            static constexpr int fine = 256;
            std::array<std::array<float, 2 * half>, fine + 1> rows;

            Kernel()
            {
                for (int r = 0; r <= fine; ++r)
                {
                    double sum = 0.0;
                    std::array<double, 2 * half> row {};

                    for (int i = 0; i < 2 * half; ++i)
                    {
                        const double t = (double) (i - half + 1) - (double) r / fine, w = t / half;
                        const double window = std::abs (w) >= 1.0 ? 0.0 : bessel (8.0 * std::sqrt (1.0 - w * w));
                        row[(size_t) i] = window * (std::abs (t) < 1.0e-9 ? 1.0 : std::sin (pi * t) / (pi * t));
                        sum += row[(size_t) i];
                    }

                    for (int i = 0; i < 2 * half; ++i)
                        rows[(size_t) r][(size_t) i] = (float) (row[(size_t) i] / sum);
                }
            }

            static double bessel (double x)
            {
                double sum = 1.0, term = 1.0;

                for (int k = 1; k < 40; ++k)
                    sum += (term *= x * x / (4.0 * k * k));

                return sum;
            }
        };

        static const Kernel& kernel()
        {
            static const Kernel k;
            return k;
        }

        std::vector<float> samples;
        int mask = 0, pos = 0;
    };

    // Four all-passes: in a row, three inside the first, or each inside the one before
    class Smear
    {
    public:
        void set (const Diffuser& d, int side, double rate)
        {
            kind = d.kind;
            amount = d.amount;

            if (kind == Diffuser::none)
                return;

            for (size_t i = 0; i < stages.size(); ++i)
                stages[i].set (std::max (1, (int) std::lround (d.ms[(size_t) side][i] * 0.001 * rate)));
        }

        void reset()
        {
            for (auto& s : stages)
                std::fill (s.samples.begin(), s.samples.end(), 0.0);
        }

        double process (double x)
        {
            switch (kind)
            {
                case Diffuser::none:       return x;
                case Diffuser::row:        return row (0, x);
                case Diffuser::nestedRow:  return around (0, x, [this] (double u) { return row (1, u); });
                case Diffuser::nested:     return nest (0, x);
            }

            return x;
        }

    private:
        struct Stage
        {
            std::vector<double> samples;
            size_t pos = 0;

            void set (int length)
            {
                if ((int) samples.size() == length)
                    return;

                samples.assign ((size_t) length, 0.0);
                pos = 0;
            }
        };

        template <typename Inner>
        double around (size_t i, double x, Inner&& inner)
        {
            auto& s = stages[i];
            const double d = inner (s.samples[s.pos]), v = x + amount * d;
            s.samples[s.pos] = v;
            s.pos = s.pos + 1 < s.samples.size() ? s.pos + 1 : 0;
            return d - amount * v;
        }

        double row (size_t i, double x)
        {
            for (; i < stages.size(); ++i)
                x = around (i, x, [] (double u) { return u; });

            return x;
        }

        double nest (size_t i, double x)
        {
            return around (i, x, [this, i] (double u) { return i + 1 < stages.size() ? nest (i + 1, u) : u; });
        }

        Diffuser::Kind kind = Diffuser::none;
        double amount = 0.0;
        std::array<Stage, 4> stages;
    };

    // How the delay wanders, in ms, left and right
    class Wander
    {
    public:
        static constexpr int every = 16;        // samples between two points

        void set (const Wow& w, double rate)
        {
            if (w.kind != wow.kind)
                restart();

            wow = w;
            step = every / rate;
        }

        void restart()
        {
            seed = 0x2545f491u;
            phase = { 0.0, 0.0 };
            walk = {};
            from = to = { 0.0, 0.0 };
            count = 0;
        }

        std::array<double, 2> next()
        {
            if (wow.kind == Wow::none)
                return { 0.0, 0.0 };

            if (count == 0)
            {
                from = to;
                to = point();
                count = every;
            }

            const double f = 1.0 - (double) --count / every;
            return { from[0] + f * (to[0] - from[0]), from[1] + f * (to[1] - from[1]) };
        }

    private:
        struct Walk { double at = 0.0, goal = 0.0, smooth = 0.0; };

        std::array<double, 2> point()
        {
            if (wow.kind == Wow::random)
            {
                const double l = stroll (walk[0], wow.speed), r = stroll (walk[1], wow.speed * wow.rightSpeed);
                return { l, wow.link * l + std::sqrt (1.0 - wow.link * wow.link) * r };
            }

            std::array<double, 2> y {};

            for (size_t c = 0; c < 2; ++c)
            {
                phase[c] += step * wow.speed * (c == 1 ? wow.rightSpeed : 1.0);
                phase[c] -= std::floor (phase[c]);
                const double s = std::sin (2.0 * pi * (phase[c] + (c == 1 ? wow.turn : 0.0)));
                y[c] = wow.depthMs * (wow.kind == Wow::sine ? s : std::asin (0.985 * s) / std::asin (0.985));
            }

            if (wow.link < 0.0)
                y[1] = -y[1];

            return y;
        }

        // Straight on to a random place, then to the next one; the corners are round
        double stroll (Walk& w, double speed)
        {
            const double d = speed * step;

            if (std::abs (w.goal - w.at) <= d)
            {
                seed ^= seed << 13;
                seed ^= seed >> 17;
                seed ^= seed << 5;
                w.goal = wow.depthMs * (seed / 2147483648.0 - 1.0);
            }

            w.at += std::clamp (w.goal - w.at, -d, d);
            w.smooth += (w.at - w.smooth) * std::min (1.0, step / 0.015);
            return w.smooth;
        }

        Wow wow {};
        double step = 0.001;
        std::uint32_t seed = 0x2545f491u;
        std::array<double, 2> phase {}, from {}, to {};
        std::array<Walk, 2> walk {};
        int count = 0;
    };

    // Value that goes to its goal in an exponential curve
    struct Slide
    {
        double now = 0.0, goal = 0.0, speed = 1.0;

        void prepare (double seconds, double rate) { speed = 1.0 - std::exp (-1.0 / (seconds * rate)); }
        void jump() { now = goal; }
        double next() { return now += (goal - now) * speed; }
    };

    // Largest prime that is not above n
    inline int primeBelow (int n)
    {
        for (; n > 3; --n)
        {
            bool prime = n % 2 != 0;

            for (int d = 3; prime && d * d <= n; d += 2)
                prime = n % d != 0;

            if (prime)
                return n;
        }

        return std::max (n, 2);
    }

    class Processor
    {
    public:
        void prepare (double sampleRate)
        {
            rate = sampleRate;
            const int length = (int) std::ceil ((maxTimeMs * 1.25 + maxLagMs) * 0.001 * rate) + 64;

            for (auto& c : sides)
            {
                c.line1.prepare (length);
                c.line2.prepare (length);
            }

            for (auto& s : times)
                s.prepare (glideSeconds, rate);

            for (auto* s : levels())
                s->prepare (levelMs * 0.001, rate);

            for (auto& s : taps)
                s.prepare (levelMs * 0.001, rate);

            wearSmooth = 1.0 - std::exp (-1.0 / (wearMs * 0.001 * rate));

            style = -1;
            reset();
        }

        void reset()
        {
            for (auto& c : sides)
            {
                c.machine.reset();
                c.smear.reset();
                c.line1.reset();
                c.line2.reset();
                c.lowCut.reset();
                c.high1.reset();
                c.high2.reset();
                c.highOut.reset();
                c.way.reset();
                c.wayBack.reset();
                c.loop.reset();
                c.wearLevel = c.worn = c.loopLevel = 0.0;
                c.out.reset();
            }

            wander.restart();
            fresh = true;
        }

        void setSettings (const Settings& s)
        {
            const auto& all = styles();
            const int wanted = std::clamp (s.style, 0, (int) all.size() - 1);
            const auto& st = all[(size_t) wanted];
            now = s;

            if (wanted != style)
            {
                style = wanted;
                wander.set (st.wow, rate);
                lowAt = highAt = -1.0;

                for (size_t c = 0; c < 2; ++c)
                {
                    sides[c].machine.set (st, rate);
                    sides[c].smear.set (st.diffuser, (int) c, rate);
                    sides[c].way.set (st.wayDb, st.way, rate);
                    sides[c].wayBack.set (st.wayDb, st.way, rate);
                    sides[c].loop.set (0.0, st.loop, rate);
                    sides[c].out.set (st.outDb, st.out, rate);
                }
            }

            if (s.lowCut != lowAt || s.highCut != highAt)
            {
                lowAt = s.lowCut;
                highAt = s.highCut;

                for (auto& c : sides)
                {
                    c.lowCut.set (st.lowCut, true, lowAt, rate);
                    c.high1.set (st.highCut, false, highAt, rate);
                    c.high2.set (st.highSecond, false, highAt, rate);
                    c.highOut.set (st.highOut, false, highAt, rate);
                }

                way.goal = st.wayUntil > 0.0 ? std::max (0.0, 1.0 - highAt / st.wayUntil) : 1.0;
            }

            drive.goal = dbToGain (lawAt (st.drive, s.driveDb));
            makeup.goal = dbToGain (lawAt (st.lift, s.driveDb) - lawAt (st.drive, s.driveDb));
            settle.goal = dbToGain (-lawAt (st.lift, s.driveDb));
            input.goal = dbToGain (s.inputDb);
            repeats.goal = std::clamp (s.repeats, 0.0, 1.25);
            const double b = std::clamp (s.blend, 0.0, 1.0) * pi / 2.0;
            dry.goal = b < pi / 2.0 ? std::cos (b) : 0.0;
            wet.goal = std::sin (b) * dbToGain (s.outputDb);
            lag.goal = std::clamp (s.lagMs, -maxLagMs, maxLagMs) * 0.001 * rate;
            setTimes();
            setPattern();

            if (fresh)
            {
                for (auto& t : times)
                    t.jump();

                for (auto* l : levels())
                    l->jump();

                for (auto& t : taps)
                    t.jump();
            }

            fresh = false;
        }

        // Left and right; any further channel stays as it is
        void process (float* const* channels, int numChannels, int numSamples)
        {
            if (numChannels < 1)
                return;

            const auto& st = styles()[(size_t) style];
            auto* left = channels[0];
            auto* right = numChannels > 1 ? channels[1] : channels[0];

            for (int i = 0; i < numSamples; ++i)
            {
                const double l = left[i], r = right[i], in = input.next();
                Frame f;
                f.drive = drive.next();
                f.makeup = makeup.next();
                f.settle = settle.next();
                f.way = way.next();
                f.repeats = repeats.next();
                f.lag = lag.next();
                f.second = 1.0 / rate;
                f.wearSmooth = wearSmooth;
                const auto w = wander.next();
                f.wow = { w[0] * 0.001 * rate, w[1] * 0.001 * rate };
                std::array<double, 2> y {};

                if (now.mode == Mode::single || now.mode == Mode::dual)
                {
                    y[0] = separate (0, l * in, f, st);
                    y[1] = separate (1, r * in, f, st);
                }
                else
                {
                    const double mono = (l + r) * in * std::sqrt (0.5);
                    y = now.mode == Mode::bounce ? bounce (mono, f, st) : rhythm (mono, f, st);
                }

                const double d = dry.next(), g = wet.next();

                for (size_t c = 0; c < 2; ++c)
                    y[c] = g * sides[c].highOut.process (sides[c].out.process (y[c]));

                left[i] = (float) (d * l + y[0]);

                if (numChannels > 1)
                    right[i] = (float) (d * r + y[1]);
            }
        }

    private:
        struct Frame
        {
            double drive, makeup, settle, way, repeats, lag;
            double second, wearSmooth;      // one sample in seconds; one-pole step of the level the wear follows
            std::array<double, 2> wow;
        };

        struct Side
        {
            Machine machine;
            Smear smear;
            Line line1, line2;
            Cut lowCut, high1, high2, highOut;
            Chain way, wayBack, loop, out;
            double wearLevel = 0.0, worn = 0.0, loopLevel = 0.0;
        };

        // Samples of line 1 that the machine and the writing take already
        static constexpr double machineLatency = filter::Oversampler::latencySamples + 0.25;

        static double enter (Side& s, double x, double back, const Frame& f, const Style& st)
        {
            if (st.wayUntil > 0.0)
                back = filtered (s.wayBack, back, f);

            if (st.loop.size() > 0)
                back = looped (s, back, f, st.loopFrom);

            if (st.wear.grow > 0.0)
                back = wearOut (s, back, f, st.wear);

            back *= f.settle;
            x = s.lowCut.inside (s.lowCut.before (x) + back);
            return s.smear.process (s.high1.process (s.machine.process (x, back, f.drive, f.makeup)));
        }

        static double looped (Side& s, double back, const Frame& f, double from)
        {
            const double y = s.loop.process (back);

            if (from <= 0.0)
                return y;

            s.loopLevel += (std::abs (back) - s.loopLevel) * f.wearSmooth;
            const double v = s.loopLevel / from, share = v * v / (1.0 + v * v);
            return back + share * (y - back);
        }

        static double wearOut (Side& s, double back, const Frame& f, const Wear& w)
        {
            s.wearLevel += (std::abs (back) - s.wearLevel) * f.wearSmooth;
            s.worn += (w.grow * s.wearLevel * (s.worn + w.seed) - s.worn / w.healSeconds) * f.second;
            s.worn = std::clamp (s.worn, 0.0, 1.0);
            return back * (1.0 - s.worn);
        }

        static double second (Side& s, double x, const Frame& f)
        {
            return s.high2.process (filtered (s.way, x, f));
        }

        static double filtered (Chain& way, double x, const Frame& f) { return x + f.way * (way.process (x) - x); }

        // Single and Dual: one side
        double separate (size_t c, double x, const Frame& f, const Style& st)
        {
            auto& s = sides[c];
            const double t1 = times[2 * c].next(), t2 = times[2 * c + 1].next();
            const double spread = (c == 0 ? 0.001 : -0.001) * rate;
            const double back = held (f.repeats * s.line2.read (t2 - 1.0), st);
            s.line1.write (enter (s, x, back, f, st));
            s.line2.write (second (s, s.line1.read (place (t1, c, st, f)), f) * f.repeats);
            return s.line1.read (place (t1 - firstSpreadMs * spread + f.lag, c, st, f)) + s.line2.read (t2 + secondSpreadMs * spread + f.lag);
        }

        // Line 1 left, line 2 right, one way back
        std::array<double, 2> bounce (double x, const Frame& f, const Style& st)
        {
            auto& s = sides[0];
            const double t1 = times[0].next(), t2 = times[1].next();
            s.line1.write (enter (s, x, held (f.repeats * s.line2.read (t2 - 1.0), st), f, st));
            s.line2.write (second (s, s.line1.read (place (t1, 0, st, f)), f));
            return { s.line1.read (place (t1 + f.lag, 0, st, f)), s.line2.read (t2 + f.lag) };
        }

        // Taps of line 1; the pattern comes back after a bar
        std::array<double, 2> rhythm (double x, const Frame& f, const Style& st)
        {
            auto& s = sides[0];
            const double step = times[0].next(), bar = times[1].next();
            const double back = held (f.repeats * s.line1.read (place (bar - 1.0, 0, st, f)), st);
            s.line1.write (enter (s, x * pattern.next(), back, f, st));
            double y = f.repeats * s.line1.read (place (bar + f.lag, 0, st, f));

            for (size_t k = 1; k < taps.size(); ++k)
                if (const double g = taps[k].next(); g > 1.0e-5)
                    y += g * s.line1.read (place (step * ((double) k + (k % 2 == 1 ? 2.0 * now.swing : 0.0)) + f.lag, 0, st, f));

            return { y, y };
        }

        // Straight up to half of loopTop, then bent towards it
        static double held (double x, const Style& st)
        {
            const double from = 0.5 * st.loopTop, a = std::abs (x);
            return a <= from ? x : std::copysign (from + from * std::tanh ((a - from) / from), x);
        }

        // Samples behind the end of line 1. A short time leaves room for the wander
        double place (double time, size_t c, const Style& st, const Frame& f) const
        {
            return std::max (time + startOf (c, st), Line::half + st.wow.depthMs * 0.001 * rate) + f.wow[c];
        }

        double startOf (size_t c, const Style& st) const
        {
            return (offsetMs + (st.diffuser.kind == Diffuser::none ? 0.0 : st.diffuser.startMs[c])) * 0.001 * rate - machineLatency;
        }

        static double lawAt (const DriveLaw& law, double db)
        {
            const double x = std::clamp (db, 0.0, 24.0) / 2.0;
            const size_t i = std::min ((size_t) 11, (size_t) x);
            return law[i] + (law[i + 1] - law[i]) * (x - (double) i);
        }

        void setTimes()
        {
            const double swing = std::clamp (now.swing, -0.25, 0.25);
            const auto ms = [] (double v) { return std::clamp (v, 0.0, maxTimeMs); };
            const double a = ms (now.time1Ms), b = ms (now.mode == Mode::single ? now.time1Ms : now.time2Ms);
            std::array<double, 4> t {};

            if (now.mode == Mode::single || now.mode == Mode::dual)
                t = { a * (1.0 + swing), a * (1.0 - swing), b * (1.0 + swing), b * (1.0 - swing) };
            else if (now.mode == Mode::bounce)
                t = { a * (1.0 + swing), std::max (0.0, b - a * swing), 0.0, 0.0 };
            else
                t = { a, ms (now.barMs), 0.0, 0.0 };

            // Scatter: every line a little shorter, each by another amount, on a prime number of samples
            constexpr std::array<double, 4> shorter { 6.0, 4.5, 8.5, 2.5 };

            for (size_t i = 0; i < t.size(); ++i)
            {
                double samples = t[i] * 0.001 * rate;

                if (now.scatter && now.mode != Mode::rhythm && t[i] > 0.0)
                    samples = primeBelow ((int) (samples - std::min (shorter[i], 0.2 * t[i]) * 0.001 * rate));

                times[i].goal = samples;
            }
        }

        // Levels of the taps: even steps down in dB, the whole pattern as loud as one hit
        void setPattern()
        {
            const int n = std::clamp (now.steps, 1, maxSteps);
            const double each = n > 1 ? dbToGain (-std::abs (now.fadeDb) / (n - 1)) : 1.0;
            double g = 1.0, sum = 0.0;
            int count = 0;

            for (int k = 0; k < maxSteps; ++k, g *= each)
            {
                const bool used = k < n && (k == 0 || k * now.time1Ms < now.barMs - 1.0);
                taps[(size_t) k].goal = used ? g : 0.0;
                sum += used ? g * g : 0.0;
                count += used ? 1 : 0;
            }

            pattern.goal = 1.0 / std::sqrt (count > 0 ? sum : 1.0);
        }

        std::array<Slide*, 10> levels() { return { &drive, &makeup, &settle, &way, &input, &repeats, &dry, &wet, &lag, &pattern }; }

        double rate = 44100.0, wearSmooth = 1.0;
        Settings now;
        int style = -1;
        bool fresh = true;
        double lowAt = -1.0, highAt = -1.0;
        std::array<Side, 2> sides;
        Wander wander;
        std::array<Slide, 4> times;             // Single, Dual: left 1, 2, right 1, 2; Bounce: 1, 2; Rhythm: step, bar
        std::array<Slide, (size_t) maxSteps> taps;
        Slide drive, makeup, settle, way, input, repeats, dry, wet, lag, pattern;
    };
}

#include "RefrainStyles.h"
