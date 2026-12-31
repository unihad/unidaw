#pragma once

// Room reverb without engine or JUCE dependencies, for the built-in "Rotunda".
// The signal goes through Gap (a delay that can repeat, with a bass shelf and
// a treble cut inside the repeats) and then into one of three shapes:
//
//  - Near and Open: a short chain of all-pass delays (Smear), a few direct
//    first echoes and eight delay lines in a ring. Every round each line hands
//    its signal to the next one; three layers of rotations let a part of it
//    leak into the others. Small angles keep single echoes apart (Coarse),
//    larger ones make a dense tail (Fine). No energy is lost in the ring, so
//    Fade alone sets how long it rings and Dull how fast the treble goes.
//  - Swell: eight all-pass stages in a row, with a second all-pass inside each
//    one in the fine grain. With Wash up the sound first rises and then falls;
//    the energy stays the same.
//
// Span stretches all times. Sway moves some of the delays. The numbers come
// from one joint fit over spans, both grains and both sides (RotundaTuning.h).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "RotundaTuning.h"

namespace dawd::rotunda
{
    constexpr double pi = 3.14159265358979323846;
    constexpr double shortestFade = 0.25, longestFade = 200.0;   // seconds
    constexpr double longestGapMs = 2000.0, openTreble = 20000.0;

    enum class Shape { near, open, swell };

    struct Settings
    {
        Shape shape = Shape::open;
        double gapMs = 0.0, repeat = 0.0;             // repeat 0..1
        double bassDb = 0.0, trebleHz = openTreble;   // -24..0; the upper end is open
        double smear = 0.25, span = 0.5, fade = 2.8;  // 0..1, 0..1, seconds
        bool coarse = false;
        double sway = 0.25, swayHz = 0.5;             // sway 0..1; the rate is for Swell
        double dull = 0.25, wash = 1.0;               // 0..1
        bool hold = false;
        double blend = 1.0;                           // 0..1
    };

    inline double dbToGain (double db)   { return std::pow (10.0, db / 20.0); }

    // Curve through values at 0, 1/2 and 1
    inline double through (double at, double a, double b, double c)
    {
        return (1.0 - at) * (1.0 - 2.0 * at) * a + 4.0 * at * (1.0 - at) * b + at * (2.0 * at - 1.0) * c;
    }

    // Straight lines between points (x, y) that go up in x
    template <size_t n>
    double between (const std::array<std::array<double, 2>, n>& points, double x)
    {
        if (x <= points.front()[0])
            return points.front()[1];

        for (size_t i = 1; i < n; ++i)
            if (x <= points[i][0])
                return points[i - 1][1] + (points[i][1] - points[i - 1][1]) * (x - points[i - 1][0]) / (points[i][0] - points[i - 1][0]);

        return points.back()[1];
    }

    // Random numbers that are the same on every machine
    struct Random
    {
        uint64_t state;
        explicit Random (uint64_t seed) : state (seed) {}

        double uniform()
        {
            uint64_t z = (state += 0x9e3779b97f4a7c15ull);
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
            return (double) ((z ^ (z >> 31)) >> 11) * 0x1.0p-53;
        }
    };

    // Ring buffer; read (0) is the newest sample
    class Delay
    {
    public:
        void prepare (double longest)
        {
            int size = 4;
            while (size < longest + 4.0)
                size *= 2;
            mask = size - 1;
            memory.assign ((size_t) size, 0.0f);
            at = 0;
        }

        void reset()                 { std::fill (memory.begin(), memory.end(), 0.0f); }
        void write (double x)        { at = (at + 1) & mask; memory[(size_t) at] = (float) x; }
        double read (int back) const { return memory[(size_t) ((at - back) & mask)]; }

        double readBetween (double back) const
        {
            const int whole = (int) back;
            const double part = back - whole, a = read (whole);
            return part == 0.0 ? a : a + part * (read (whole + 1) - a);
        }

        // Curve through four samples: keeps more treble; `back` is at least 1
        double readSmooth (double back) const
        {
            const int whole = (int) back;
            const double f = back - whole, b = read (whole);
            if (f == 0.0)
                return b;

            const double a = read (whole - 1), c = read (whole + 1), d = read (whole + 2);
            return b + 0.5 * f * (c - a + f * (2.0 * a - 5.0 * b + 4.0 * c - d + f * (3.0 * (b - c) + d - a)));
        }

    private:
        std::vector<float> memory;
        int mask = 0, at = 0;
    };

    // A number that moves to its goal without a jump
    struct Slide
    {
        double now = 0.0, goal = 0.0;

        void jump()             { now = goal; }
        double next (double f)  { now = std::abs (goal - now) < 1.0e-6 ? goal : now + (goal - now) * f; return now; }
    };

    // Second-order filter for the bass shelf and the treble cut, one per side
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

        void reset()   { s1 = s2 = 0.0; }

        void lowShelf (double db, double rate)
        {
            // the corner goes up with a deep cut
            const double hz = 200.0 + 100.0 * std::max (0.0, (-db - 12.0) / 12.0);
            const double a = std::pow (10.0, db / 40.0), w = 2.0 * pi * hz / rate, c = std::cos (w), al = std::sin (w) * std::sqrt (0.5) * 2.0 * std::sqrt (a);
            const double d = (a + 1.0) + (a - 1.0) * c + al;
            b0 = a * ((a + 1.0) - (a - 1.0) * c + al) / d;
            b1 = 2.0 * a * ((a - 1.0) - (a + 1.0) * c) / d;
            b2 = a * ((a + 1.0) - (a - 1.0) * c - al) / d;
            a1 = -2.0 * ((a - 1.0) + (a + 1.0) * c) / d;
            a2 = ((a + 1.0) + (a - 1.0) * c - al) / d;
        }

        void lowPass (double hz, double rate)
        {
            const double w = 2.0 * pi * std::min (hz, rate * 0.49) / rate, c = std::cos (w), al = std::sin (w) * std::sqrt (0.5), d = 1.0 + al;
            b1 = (1.0 - c) / d;
            b0 = b2 = 0.5 * b1;
            a1 = -2.0 * c / d;
            a2 = (1.0 - al) / d;
        }

        void open()    { b0 = 1.0; b1 = b2 = a1 = a2 = 0.0; }
    };

    // ------------------------------------------------------------ Near, Open

    class Ring
    {
    public:
        static constexpr size_t lines = RoomTuning::lines;

        void prepare (double sampleRate)
        {
            rate = sampleRate;
            const double longest = RoomTuning::longest * scale() + rate * 0.02;

            for (auto& l : line)
                l.prepare (longest);
            for (auto& i : input)
                i.prepare (0.7 * rate);
            for (auto& side : chain)
                for (auto& c : side)
                    c.prepare (0.01 * rate);

            glide = 1.0 - std::exp (-1.0 / (0.06 * rate));
            reset();
        }

        void reset()
        {
            for (auto& l : line)      l.reset();
            for (auto& i : input)     i.reset();
            for (auto& side : chain)
                for (auto& c : side)  c.reset();

            low = {};
            firstLow = {};
            echoLow = {};
            fresh = restart = true;
            clock = 0;
            Random random (77);
            for (auto& p : phase)
                p = random.uniform();
        }

        void set (const RoomTuning& t, const Settings& s)
        {
            const double span = std::clamp (s.span, 0.0, 1.0), k = scale();
            tune = &t;
            const auto grain = (size_t) (s.coarse ? 1 : 0);

            for (size_t l = 0; l < lines; ++l)
                length[l].goal = std::max (4.0, std::round (4.0 * k * std::round (std::exp (through (span, t.length[0][l], t.length[1][l], t.length[2][l])))));

            for (size_t i = 0; i < t.angle[0].size(); ++i)
                angle[i].goal = t.angle[grain][i] * pi / 2.0;

            const double fade = std::clamp (s.fade, shortestFade, longestFade);
            // How long the ring really stands: slow fades need no correction. The
            // level is the same 0.5 s after the start (earlier in short fades)
            const double stay = std::pow (between (t.stay[grain], span), std::clamp (std::log (6.2 / fade) / std::log (6.2 / 2.8), 0.0, 1.0));
            const double lift = 60.0 * std::min (0.5, 0.18 * fade) / fade * (1.0 / stay - 1.0);
            const double feed = s.hold ? 0.0 : between (t.feed, std::log (fade)) * std::exp (through (span, t.tail[0], t.tail[1], t.tail[2])) * std::pow (10.0, (between (t.even[grain], span) + lift) / 20.0);

            std::array<double, 2> before {};

            for (size_t side = 0; side < 2; ++side)
            {
                for (size_t l = 0; l < lines; ++l)
                {
                    in[side][l].goal = t.in[grain][side][l] * feed;
                    out[side][l].goal = t.out[grain][side][l];
                }

                before[side] = 400.0 * through (span, t.before[0][side], t.before[1][side], t.before[2][side]);
            }

            // in a small room the chain is shorter: nothing may come later because of it.
            // Both sides have the same chain, so Smear does not widen a mono signal
            double chainLength = std::min ({ t.chainLength, before[0], before[1] });
            for (const auto& at : t.firstAt)
                chainLength = std::min (chainLength, between (at, span));
            for (size_t side = 0; side < 2; ++side)
                start[side] = (int) std::lround (k * (before[side] - chainLength));

            // the first echoes; the later ones have lost their share of Fade
            for (size_t e = 0; e < echoes; ++e)
            {
                const double at = between (t.firstAt[e], span), late = (at - between (t.firstAt[0], span)) / 44100.0;
                echoAt[e].goal = k * std::round (at - chainLength);
                first[e].goal = s.hold ? 0.0 : between (t.first[e], span) * between (t.feed, std::log (fade)) * std::pow (10.0, -3.0 * late / fade - t.firstSmear / 20.0 * std::clamp (s.smear, 0.0, 1.0));
            }

            // Smear: the chain keeps its length and only its gain moves
            const double g = t.smear * std::pow (std::clamp (s.smear, 0.0, 1.0), t.smearPower);
            smear.goal = g;
            Random random (t.chainSeed);

            // uneven stages; together they are always as long as the chain
            std::array<double, RoomTuning::mostStages> part {};
            double sum = 0.0;

            for (size_t i = 0; i < t.stages; ++i)
                sum += part[i] = 1.0 + t.uneven * (2.0 * random.uniform() - 1.0);
            for (size_t i = 0; i < t.stages; ++i)
                chainAt[i] = std::max (1, (int) std::lround (k * chainLength * part[i] / sum));

            // Losses per second; each line and each late echo takes its share by its own
            // length. Dull is a low pass with one pole: at half the sample rate (of
            // 44.1 kHz) it loses `losses[0]` dB per second, one filter never more than `mostLoss`
            const double dull = s.hold ? 0.0 : std::clamp (s.dull, 0.0, 1.0);
            const std::array<double, 2> losses = lossesAt (t, dull, std::log (fade));

            for (size_t e = 0; e < echoes; ++e)
                echoTop[e].goal = lowPole (std::min (t.mostLoss, losses[0] * (between (t.firstAt[e], span) - between (t.firstAt[0], span)) / 44100.0));

            for (size_t l = 0; l < lines; ++l)
            {
                const double seconds = length[l].goal / rate;
                keep[l].goal = s.hold ? 1.0 : std::pow (10.0, -3.0 * seconds / (fade * stay));
                top[l].goal = lowPole (std::min (t.mostLoss, losses[0] * seconds));
            }

            firstTop = s.hold ? 0.0 : std::clamp (losses[1], 0.0, 0.95);

            // Sway: the longest lines move
            const double depth = s.hold ? 0.0 : t.swayMs / 1000.0 * rate * std::pow (std::clamp (s.sway, 0.0, 1.0), 1.5);
            sway = depth;
            std::array<size_t, lines> order {};
            for (size_t l = 0; l < lines; ++l)
                order[l] = l;
            std::sort (order.begin(), order.end(), [this] (size_t a, size_t b) { return length[a].goal > length[b].goal; });
            for (auto& w : swing)
                w.goal = 0.0;
            for (size_t i = 0; i < moving; ++i)
                swing[order[i]].goal = std::min (depth, 0.4 * length[order[i]].goal);

            if (fresh)
                eachSlide ([] (Slide& v) { v.jump(); });

            fresh = false;
        }

        void process (const std::array<double, 2>& x, std::array<double, 2>& y)
        {
            if ((clock++ & 15) == 0)
                slideAll();

            std::array<double, 2> direct {};

            for (size_t side = 0; side < 2; ++side)
            {
                double v = x[side];
                for (size_t c = 0; c < tune->stages; ++c)
                {
                    const double d = chain[side][c].read (chainAt[c] - 1), o = smear.now * v + d;
                    chain[side][c].write (v - smear.now * o);
                    v = o;
                }
                input[side].write (v);
            }

            for (size_t e = 0; e < echoes; ++e)
            {
                echoBack[e] += echoStep[e];
                const double v = input[e & 1].readBetween (echoBack[e]);
                echoLow[e] = v + echoTop[e].now * (echoLow[e] - v);
                direct[e < 4 ? e >> 1 : e & 1] += first[e].now * echoLow[e];
            }

            for (size_t o = 0; o < 2; ++o)
                y[o] = firstLow[o] = direct[o] + firstTop * (firstLow[o] - direct[o]);

            alignas (64) std::array<double, lines> v;

            for (size_t l = 0; l < lines; ++l)
            {
                back[l] += step[l];
                v[l] = line[l].readBetween (back[l]) * keep[l].now;
            }

            for (size_t l = 0; l < lines; ++l)
            {
                v[l] = low[l] = v[l] + top[l].now * (low[l] - v[l]);
            }

            for (size_t o = 0; o < 2; ++o)
                for (size_t l = 0; l < lines; ++l)
                    y[o] += out[o][l].now * v[l];

            for (size_t half = 1, i = 0; half < lines; half *= 2)
                for (size_t a = 0; a < lines; ++a)
                    if ((a & half) == 0)
                    {
                        const double p = v[a], q = v[a + half];
                        v[a] = cosine[i] * p - sine[i] * q;
                        v[a + half] = sine[i] * p + cosine[i] * q;
                        ++i;
                    }

            const double l = input[0].read (start[0]), r = input[1].read (start[1]);

            for (size_t n = 0; n < lines; ++n)
            {
                const size_t to = (n + 1) & (lines - 1);
                line[to].write (v[n] + in[0][to].now * l + in[1][to].now * r + 1.0e-20);
            }
        }

    private:
        static constexpr size_t moving = 3, echoes = RoomTuning::echoes;
        static constexpr std::array<size_t, echoes> pace { 2, 3, 3, 2, 4, 4 };     // phase of each first echo
        double scale() const                       { return rate / 44100.0; }

        // Over Dull and the log of Fade: treble loss in dB per second, treble loss of the first echoes
        static std::array<double, 2> lossesAt (const RoomTuning& t, double dull, double logFade)
        {
            size_t i = 0, j = 0;
            while (i + 2 < t.dullAt.size() && dull > t.dullAt[i + 1])
                ++i;
            while (j + 2 < t.dullFade.size() && logFade > t.dullFade[j + 1])
                ++j;

            const double u = std::clamp ((dull - t.dullAt[i]) / (t.dullAt[i + 1] - t.dullAt[i]), 0.0, 1.0), v = std::clamp ((logFade - t.dullFade[j]) / (t.dullFade[j + 1] - t.dullFade[j]), 0.0, 1.0);
            std::array<double, 2> r {};
            for (size_t n = 0; n < r.size(); ++n)
            {
                auto between = [] (double a, double b, double f) { return a > 0.0 && b > 0.0 ? a * std::pow (b / a, f) : a + f * (b - a); };
                r[n] = between (between (t.dull[i][j][n], t.dull[i][j + 1][n], v), between (t.dull[i + 1][j][n], t.dull[i + 1][j + 1][n], v), u);
            }
            return r;
        }

        // Pole of a low pass that is 1 at 0 Hz and lets the treble go by `db`
        double lowPole (double db) const
        {
            const double r = std::pow (10.0, std::min (db, 60.0) / 20.0), pole = (r - 1.0) / (r + 1.0);
            return std::pow (pole, 44100.0 / rate);
        }

        template <typename Work>
        void eachSlide (Work&& work)
        {
            for (auto& a : angle)          work (a);
            for (auto& s : swing)          work (s);
            for (auto& f : first)          work (f);
            for (auto& e : echoAt)         work (e);
            for (auto& e : echoTop)        work (e);
            for (size_t l = 0; l < lines; ++l)
            {
                work (length[l]); work (keep[l]); work (top[l]);
                for (size_t s = 0; s < 2; ++s) { work (in[s][l]); work (out[s][l]); }
            }
            work (smear);
        }

        // Every 16 samples
        void slideAll()
        {
            const double f = std::min (1.0, glide * 16.0);
            eachSlide ([f] (Slide& v) { v.next (f); });

            for (size_t i = 0; i < angle.size(); ++i)
            {
                cosine[i] = std::cos (angle[i].now);
                sine[i] = std::sin (angle[i].now);
            }

            for (size_t l = 0; l < lines; ++l)
            {
                phase[l] += 16.0 * tune->swayHz * (0.75 + 0.07 * (double) l) / rate;
                phase[l] -= std::floor (phase[l]);
                const double want = std::max (0.0, length[l].now - 1.0 + swing[l].now * std::sin (2.0 * pi * phase[l]));

                if (restart || std::abs (want - back[l]) < 1.0e-7)
                    back[l] = want;                 // at rest on a whole sample: no loss between two of them
                step[l] = (want - back[l]) / 16.0;
            }

            // the first echoes sway too, the same on both sides: a mono signal keeps its width
            for (size_t e = 0; e < echoes; ++e)
            {
                const double want = echoAt[e].now + tune->swayFirst * sway * (1.0 + std::sin (2.0 * pi * phase[pace[e]]));
                if (restart || std::abs (want - echoBack[e]) < 1.0e-7)
                    echoBack[e] = want;
                echoStep[e] = (want - echoBack[e]) / 16.0;
            }

            restart = false;
        }

        double rate = 44100.0, glide = 0.001, firstTop = 0.0, sway = 0.0;
        const RoomTuning* tune = nullptr;
        unsigned clock = 0;
        bool fresh = true, restart = true;
        std::array<Delay, lines> line;
        std::array<Delay, 2> input;
        std::array<std::array<Delay, RoomTuning::mostStages>, 2> chain;
        std::array<int, RoomTuning::mostStages> chainAt {};
        std::array<Slide, lines> length, keep, top, swing;
        std::array<std::array<Slide, lines>, 2> in, out;
        std::array<Slide, 12> angle;
        std::array<Slide, echoes> first, echoAt, echoTop;
        std::array<double, echoes> echoBack {}, echoStep {}, echoLow {};
        std::array<int, 2> start {};
        Slide smear;
        std::array<double, lines> low {}, phase {}, back {}, step {};
        std::array<double, 12> cosine {}, sine {};
        std::array<double, 2> firstLow {};
    };

    // ----------------------------------------------------------------- Swell

    class Swell
    {
    public:
        void prepare (double sampleRate)
        {
            rate = sampleRate;
            Random random (3);

            for (auto& s : startPhase)
                for (auto& p : s)
                    p = random.uniform();

            for (auto& stage : line)
                for (auto& layer : stage)
                    for (auto& side : layer)
                        side.prepare (SwellTuning::longest / 44100.0 * rate + 8.0);

            glide = 1.0 - std::exp (-1.0 / (0.06 * rate));
            reset();
        }

        void reset()
        {
            for (auto& stage : line)
                for (auto& layer : stage)
                    for (auto& side : layer)
                        side.reset();

            phase = startPhase;
            fresh = restart = true;
            clock = 0;
        }

        void set (const Settings& s)
        {
            const auto& t = swellTuning();
            const double span = std::clamp (s.span, 0.0, 1.0), wash = std::clamp (s.wash, 0.0, 1.0);
            const double size = t.shortest + (1.0 - t.shortest) * span * span, k = rate / 44100.0;
            const size_t grain = s.coarse ? 1 : 0;

            // Another grain: the inner all-passes come or go, so start clean
            if (! fresh && grain != nowGrain)
                reset();

            nowGrain = grain;

            for (size_t i = 0; i < stages; ++i)
                for (size_t side = 0; side < 2; ++side)
                {
                    length[i][outer][side].goal = k * (t.outer[grain][side][i] * size) - 1.0;
                    length[i][inner][side].goal = k * (t.inner[side][i] * size) - 1.0;
                }

            gain.goal = std::cos (t.wash * wash);
            hz = std::clamp (s.swayHz, 0.0, 40.0);
            swing.goal = t.sway / std::sqrt (std::max (1.0, hz)) * std::clamp (s.sway, 0.0, 1.0);

            if (fresh)
            {
                eachLength ([] (Slide& l) { l.jump(); });
                gain.jump();
                swing.jump();
            }

            fresh = false;
        }

        void process (const std::array<double, 2>& x, std::array<double, 2>& y)
        {
            if ((clock++ & 15) == 0)
                slideAll();

            const auto& t = swellTuning();
            const double g = gain.now, c = std::cos (t.turn), s0 = std::sin (t.turn);
            y = x;

            for (size_t i = 0; i < stages; ++i)
            {
                // the turns between the sides go one way and then the other
                const double s = i % 2 == 0 ? s0 : -s0;
                std::array<double, 2> in {}, out {};

                for (size_t side = 0; side < 2; ++side)
                {
                    out[side] = g * y[side] + read (i, outer, side);
                    in[side] = y[side] - g * out[side];
                }

                if (nowGrain == 0)
                {
                    std::array<double, 2> deep {};

                    for (size_t side = 0; side < 2; ++side)
                    {
                        const double q = g * in[side] + read (i, inner, side);
                        deep[side] = in[side] - g * q;
                        in[side] = q;
                    }

                    line[i][inner][0].write (c * deep[0] - s * deep[1] + 1.0e-20);
                    line[i][inner][1].write (s * deep[0] + c * deep[1] + 1.0e-20);
                }

                line[i][outer][0].write (c * in[0] - s * in[1] + 1.0e-20);
                line[i][outer][1].write (s * in[0] + c * in[1] + 1.0e-20);
                y = out;
            }
        }

    private:
        static constexpr size_t stages = SwellTuning::stages, outer = 0, inner = 1;
        template <typename T> using PerLine = std::array<std::array<std::array<T, 2>, 2>, stages>;   // stage, layer, side

        double read (size_t i, size_t layer, size_t side)
        {
            auto& b = back[i][layer][side];
            b += step[i][layer][side];
            return line[i][layer][side].readSmooth (b);
        }

        template <typename Work>
        void eachLength (Work&& work)
        {
            for (auto& stage : length)
                for (auto& layer : stage)
                    for (auto& side : layer)
                        work (side);
        }

        void slideAll()
        {
            const double f = std::min (1.0, glide * 16.0);
            gain.next (f);
            swing.next (f);
            const auto& t = swellTuning();

            for (size_t i = 0; i < stages; ++i)
                for (size_t layer = 0; layer < (nowGrain == 0 ? 2u : 1u); ++layer)
                {
                    auto& p = phase[i][layer];
                    p += 16.0 * hz / rate;
                    p -= std::floor (p);

                    // Sway only makes the lines shorter, both sides together: a mono signal keeps its width
                    const double wave = t.middle + (1.0 - t.middle) * std::sin (2.0 * pi * p);

                    for (size_t side = 0; side < 2; ++side)
                    {
                        const double want = std::max (1.0, length[i][layer][side].next (f) * (1.0 - swing.now * wave) - 1.0);
                        auto& b = back[i][layer][side];

                        if (restart || std::abs (want - b) < 1.0e-7)
                            b = want;
                        step[i][layer][side] = (want - b) / 16.0;
                    }
                }

            restart = false;
        }

        double rate = 44100.0, glide = 0.001, hz = 0.5;
        size_t nowGrain = 0;
        unsigned clock = 0;
        bool fresh = true, restart = true;
        PerLine<Delay> line;
        PerLine<Slide> length;
        PerLine<double> back {}, step {};
        std::array<std::array<double, 2>, stages> phase {}, startPhase {};
        Slide gain, swing;
    };

    // ------------------------------------------------------------- processor

    class Processor
    {
    public:
        void prepare (double sampleRate)
        {
            rate = sampleRate;
            ring.prepare (rate);
            swell.prepare (rate);

            for (auto& g : gap)
                g.prepare (longestGapMs / 1000.0 * rate + 4.0);

            glide = 1.0 - std::exp (-16.0 / (0.02 * rate));
            reset();
        }

        void reset()
        {
            ring.reset();
            swell.reset();
            for (auto& g : gap)    g.reset();
            for (auto& s : bass)   s.reset();
            for (auto& t : treble) t.reset();
            fadeIn = 1.0;
            fresh = true;
            clock = 0;
        }

        void setSettings (const Settings& s)
        {
            aim = s;
            gapAim = (int) std::lround (std::clamp (s.gapMs, 0.0, longestGapMs) / 1000.0 * rate);

            if (fresh)
            {
                shape = aim.shape;
                gapNow = gapAim;
            }

            setShape();
            const double b = std::clamp (s.blend, 0.0, 1.0), w = std::clamp (s.wash, 0.0, 1.0);
            dry.goal = std::min (1.0, 2.0 * (1.0 - b));
            wet.goal = std::pow (std::min (1.0, 2.0 * b), 1.5);
            // Swell takes Wash inside, so there all of it counts
            past.goal = shape == Shape::swell ? 0.0 : std::sqrt (1.0 - w);
            room.goal = shape == Shape::swell ? 1.0 : std::sqrt (w);
            repeat.goal = std::min (0.997, std::sqrt (std::clamp (s.repeat, 0.0, 1.0)));
            bassDb.goal = std::clamp (s.bassDb, -24.0, 0.0);
            trebleOct.goal = std::log2 (std::clamp (s.trebleHz, 200.0, openTreble));

            if (fresh)
            {
                for (auto* v : all())
                    v->jump();
                setFilters();
            }

            fresh = false;
        }

        // data: one or two channels
        void process (float* const* data, int numChannels, int n)
        {
            for (int i = 0; i < n; ++i)
            {
                if ((clock++ & 15) == 0)
                {
                    const double filterBefore = bassDb.now + trebleOct.now;
                    for (auto* v : all())
                        v->next (glide);
                    if (filterBefore != bassDb.now + trebleOct.now)
                        setFilters();
                }

                // another shape or another Gap: out and in within 20 ms
                const bool change = shape != aim.shape || gapNow != gapAim;
                fadeIn = std::clamp (fadeIn + (change ? -1.0 : 1.0) / (0.01 * rate), 0.0, 1.0);

                if (change && fadeIn <= 0.0)
                {
                    if (shape != aim.shape)
                    {
                        ring.reset();
                        swell.reset();
                    }
                    shape = aim.shape;
                    gapNow = gapAim;
                    setSettings (aim);
                }

                const std::array<double, 2> x { data[0][i], numChannels > 1 ? data[1][i] : data[0][i] };
                std::array<double, 2> d {}, y {};

                for (size_t s = 0; s < 2; ++s)
                {
                    // without a Gap there is nothing to repeat
                    const bool repeats = gapNow * 1000.0 >= rate;
                    if (repeats)
                        d[s] = treble[s].process (bass[s].process (gap[s].read (gapNow - 1)));
                    double v = x[s] + (repeats ? repeat.now * d[s] : 0.0);
                    if (std::abs (v) > 4.0)
                        v = std::copysign (4.0 + 4.0 * std::tanh ((std::abs (v) - 4.0) / 4.0), v);     // full Repeat adds up without end
                    gap[s].write (v);
                    if (! repeats)
                        d[s] = treble[s].process (bass[s].process (gap[s].read (gapNow)));
                }

                if (shape == Shape::swell)
                    swell.process (d, y);
                else
                    ring.process (d, y);

                for (int c = 0; c < std::min (2, numChannels); ++c)
                {
                    const auto s = (size_t) c;
                    data[c][i] = (float) (dry.now * x[s] + wet.now * fadeIn * (past.now * d[s] + room.now * y[s]));
                }
            }
        }

    private:
        double rate = 44100.0, glide = 0.01, fadeIn = 1.0;
        Settings aim;
        Shape shape = Shape::open;
        Ring ring;
        Swell swell;
        std::array<Delay, 2> gap;
        std::array<Biquad, 2> bass, treble;
        int gapNow = 0, gapAim = 0;
        unsigned clock = 0;
        bool fresh = true;
        Slide dry, wet, past, room, repeat, bassDb, trebleOct;

        std::array<Slide*, 7> all()   { return { &dry, &wet, &past, &room, &repeat, &bassDb, &trebleOct }; }

        void setShape()
        {
            if (shape == Shape::swell)
                swell.set (aim);
            else
                ring.set (shape == Shape::near ? nearTuning() : openTuning(), aim);
        }

        void setFilters()
        {
            for (size_t s = 0; s < 2; ++s)
            {
                if (bassDb.now > -0.01)
                    bass[s].open();
                else
                    bass[s].lowShelf (bassDb.now, rate);

                if (trebleOct.now >= std::log2 (openTreble) - 1.0e-6)
                    treble[s].open();
                else
                    treble[s].lowPass (std::exp2 (trebleOct.now), rate);
            }
        }
    };
}
