#pragma once

// Signal path of the built-in "Skein" (comb with up to four tuned strands)
// without engine or JUCE dependencies (the plugin in Skein.cpp wraps it; an
// offline harness can run it on raw samples).
//
//   in -> 2x up -> each strand: + loop -> soften -> memory
//                                  |                  | read at the strand's delay
//                                  +<- soft limit <---+
//   (a low shelf in front takes out what the loop would pile up below the note)
//   sum of the strands (line + read) -> blend with the input -> 2x down -> out
//
// One strand delayed by one period of a note rings at that note and its
// harmonics. The strands of a stack stand at fixed ratios to the note, so
// they ring as a chord. Regen is a decay time, not a gain: every note
// rings equally long, low or high.
//
// Three motions:
//   sweep   - the wave moves the delay of every strand up and down
//   through - each strand splits: one half moves (it feeds the loop), the
//             other stays, Gap behind the note, and is only heard
//   walk    - the delays stay, the wave fades from strand to strand round
//             the stack
// Wide gives every strand a twin moved by the opposite wave and turns the two
// towards opposite sides. Every strand and side has a memory of its own.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace dawd::skein
{
    constexpr double pi = 3.14159265358979323846;
    constexpr int maxStrands = 4, numStacks = 21;

    enum class Motion { sweep, through, walk };
    enum class Path { there, up, down };

    struct Settings
    {
        double semitones = 24.0;   // above C0 (16.35 Hz)
        double regen = 0.0;        // 0..1
        int stack = 0;             // index into stacks
        double strands = 1.0;      // 1..4; walk: the strand where the walk starts
        double spread = 0.0;       // 0..1: strands out of tune by up to 60 cents
        double soften = 0.0;       // 0..1
        double wide = 0.0;         // 0..1
        double comb = 1.0;         // 0..1: 0 = input only
        bool flip = false;         // strands and loop with the opposite sign
        Motion motion = Motion::sweep;
        double gap = 0.0;          // 0..1, through only
        Path path = Path::there;   // walk only
        double travel = 0.0;       // 0..1
    };

    // Place of the block on the wave: cycles since the song start
    struct Position { double cycles = 0.0, cyclesPerSecond = 0.0; };

    struct Tuning
    {
        std::array<double, maxStrands> spreadCents { 40.0, -40.0, -60.0, 60.0 };
        double lagHz = 4.0;             // the wave runs through a one-pole low pass
        double stepSeconds = 0.002;     // walk: a wave that jumps back fades
        double gapFrom = 4.0;            // Gap and the wave leave this much of a delay alone (samples at the double rate)
        double travelFrom = 7.0;
        double gapShare = 0.2;          // Gap at the top, as a share of the delay
        double windowSlope = 29.0 / 30.0;   // walk: how fast a strand fades with its distance
        double limitLevel = 2.0;        // the loop never gets past this level
        double shelfRatio = 0.25;       // corner of the low shelf as a share of the strand's note ...
        double shelfTop = 60.0;         // ... and at most this many Hz
        double shelfFloor = 0.1;        // it takes out 20 dB at most
        double wideFade = 0.1;          // Wide up to here fades the twins in
        double wideTurn = pi / 80;      // Wide turns the two sides into each other by this angle at every pass
        double glideSeconds = 0.02;     // knobs glide
        double regenHz = 261.63;        // the note whose loop gain is the sine of Regen; longer delays lose more per turn
        double regenTop = 0.999;        // the same loop gain at the top of the knob
        double levelPower = 0.25;        // the longer the loop rings, the quieter it is fed
    };

    // Ratios of the four strands to the note (names in Skein.cpp, same order)
    constexpr std::array<std::array<double, maxStrands>, numStacks> stacks { {
        { 1, 1.0006, 1.0009, 1.0012 },              // unison, a breath apart
        { 1, 2, 4, 8 },                             // octaves
        { 1, 3.0 / 2, 9.0 / 4, 27.0 / 8 },          // fifths
        { 1, 4.0 / 3, 16.0 / 9, 64.0 / 27 },        // fourths
        { 1, 7.0 / 5, 28.0 / 15, 112.0 / 45 },      // fourths, one of them wide
        { 1, 5.0 / 4, 3.0 / 2, 2 },                 // major
        { 1, 6.0 / 5, 3.0 / 2, 2 },                 // minor
        { 1, 11.0 / 9, 3.0 / 2, 2 },                // third between minor and major
        { 1, 5.0 / 4, 2, 12.0 / 5 },                // major and minor third
        { 1, 9.0 / 8, 3.0 / 2, 2 },                 // second instead of the third
        { 1, 4.0 / 3, 3.0 / 2, 2 },                 // fourth instead of the third
        { 1, 5.0 / 4, 3.0 / 2, 7.0 / 4 },           // seventh
        { 1, 5.0 / 4, 3.0 / 2, 15.0 / 8 },          // major seventh
        { 1, 6.0 / 5, 3.0 / 2, 9.0 / 5 },           // minor seventh
        { 1, 5.0 / 4, 25.0 / 16, 125.0 / 64 },      // major thirds
        { 1, 6.0 / 5, 36.0 / 25, 216.0 / 125 },     // minor thirds
        { 1, 9.0 / 8, 81.0 / 64, 729.0 / 512 },     // whole tones
        { 1, 7.0 / 5, 49.0 / 25, 343.0 / 125 },     // tritones
        { 1, 2, 4, 6 },                             // even harmonics
        { 1, 3, 5, 7 },                             // odd harmonics
        { 1, 1.4413, 1.5504, 1.7293 } } };          // clang

    // Time until a strand is 60 dB down: Regen sets it, the note does not
    inline double ringSeconds (double regen, const Tuning& t = {})
    {
        return 3 * std::log (10.0) / (-t.regenHz * std::log (std::max (1.0e-9, t.regenTop * std::sin (pi / 2 * regen))));
    }

    // Half band low pass of 31 taps for the way up and down (equal ripple,
    // transition 0.166 of the double rate around its quarter): the centre is
    // 1/2, every second tap 0; these are the others from the centre out.
    // They add up to 1/4, so DC passes unchanged.
    constexpr int halfBandReach = 15;   // delay in samples at the double rate
    constexpr std::array<double, 8> halfBand { 0.31369583, -0.09291029, 0.04379162, -0.02148127, 0.00982685, -0.00390071, 0.00122420, -0.00024623 };

    class Processor
    {
    public:
        explicit Processor (Tuning t = {}) : tuning (t) {}

        // The two half bands wait 15 samples each at the double rate
        static constexpr int latencySamples = 15;

        void prepare (double sampleRate, int channels)
        {
            rate = sampleRate;
            softenStep = 2 * std::max (1, (int) std::lround (rate / 44100.0));
            // lowest note, twice as long by the wave, out of tune and with the gap
            const auto longest = (size_t) (2 * rate / 16.35 * 2.1 * 1.04 * 1.2) + 64;
            size_t size = 1;
            while (size < longest) size *= 2;
            sides.assign ((size_t) std::clamp (channels, 1, 2), Side {});
            for (auto& s : sides)
                for (auto& t : s.strands) t.memory.assign (size, 0.0f);

            mask = size - 1;
            glide = 1 - std::exp (-1 / (tuning.glideSeconds * rate));
            lag = 1 - std::exp (-1 / (rate / (2 * pi * tuning.lagHz)));
            step = 1 - std::exp (-1 / (tuning.stepSeconds * rate));
            settled = false;
            untilShelf = 0;
        }

        void reset()
        {
            for (auto& s : sides)
            {
                s.up = {};
                s.down = {};
                for (auto& t : s.strands) t.clear();
            }

            write = 0;
            untilShelf = 0;
            settled = false;
        }

        void setSettings (const Settings& s) { settings = s; }

        void process (float* const* audio, int channels, int samples, Position pos)
        {
            channels = std::min (channels, (int) sides.size());
            const Target target = targets();

            for (int n = 0; n < samples; ++n)
            {
                const double cycles = pos.cycles + pos.cyclesPerSecond * n / rate;
                move (target, cycles - std::floor (cycles));

                tick (audio, channels, n);
                write += 2;
                before = now;
            }
        }

    private:
        // Low shelf, second order, Q 0.707: gain at DC, 1 far above the corner
        struct Shelf
        {
            double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;

            void set (double corner, double gain)   // corner in radians per sample
            {
                const double a = std::sqrt (std::max (1.0e-6, gain)), c = std::cos (corner), k = std::sin (corner) * std::sqrt (2 * a);
                const double a0 = (a + 1) + (a - 1) * c + k;
                b0 = a * ((a + 1) - (a - 1) * c + k) / a0;
                b1 = 2 * a * ((a - 1) - (a + 1) * c) / a0;
                b2 = a * ((a + 1) - (a - 1) * c - k) / a0;
                a1 = -2 * ((a - 1) + (a + 1) * c) / a0;
                a2 = ((a + 1) + (a - 1) * c - k) / a0;
            }
        };

        struct Strand
        {
            std::vector<float> memory;
            std::array<double, 16> soft1 {}, soft2 {};   // the line on its way through soften
            double loop = 0, z1 = 0, z2 = 0;   // z: the shelf
            bool silent = true;

            void clear()
            {
                std::fill (memory.begin(), memory.end(), 0.0f);
                soft1 = soft2 = {};
                loop = z1 = z2 = 0;
                silent = true;
            }
        };

        struct Side
        {
            std::array<Strand, maxStrands> strands;
            std::array<double, 32> up {};       // input at the base rate
            std::array<double, 64> down {};     // output at the double rate
            unsigned upAt = 0, downAt = 0;
            double out = 0;

            // Way up, phase 0 then 1: the centre tap falls on every second sample
            double raise (double in, int phase)
            {
                if (phase == 1)
                    return up[(upAt++ - 7) & 31];

                up[upAt & 31] = in;
                double x = 0;

                for (unsigned k = 0; k < 8; ++k)
                    x += 2 * halfBand[k] * (up[(upAt - 7 + k) & 31] + up[(upAt - 8 - k) & 31]);

                return x;
            }

            // Way down: the filtered value counts at phase 0
            double lower (double v, int phase)
            {
                down[downAt & 63] = v;
                double x = 0;

                if (phase == 0)
                {
                    x = 0.5 * down[(downAt - halfBandReach) & 63];

                    for (unsigned k = 0; k < 8; ++k)
                        x += halfBand[k] * (down[(downAt - halfBandReach + 2 * k + 1) & 63] + down[(downAt - halfBandReach - 2 * k - 1) & 63]);
                }

                ++downAt;
                return x;
            }
        };

        // What the knobs ask for
        struct Target
        {
            double period = 0, decay = 0, soften = 0, comb = 0, sign = 1, travel = 0, gap = 0, twin = 0, near = 0, far = 0, cosine = 1, sine = 0;
            std::array<double, maxStrands> ratio {}, gain {};
        };

        // One moment: delay and gain of every read
        struct Moment
        {
            std::array<double, maxStrands> still {}, plus {}, minus {};   // delays at the double rate
        };

        Tuning tuning;
        Settings settings;
        double rate = 44100, glide = 1, lag = 1, step = 1;
        std::vector<Side> sides;
        size_t mask = 0;
        size_t write = 0;
        int softenStep = 2;
        bool settled = false;
        Target knobs;                // gliding
        Moment now, before;
        std::array<double, maxStrands> share {};   // gains of the strands
        std::array<double, maxStrands> regenGain {}, gainRatio {};   // and what they were worked out from
        double gainPeriod = 0, gainDecay = 0;
        Shelf shelf;                 // the same for all strands, from the first
        int untilShelf = 0;
        double level = 1, wave = 0;
        bool split = false;

        Target targets() const
        {
            Target t;
            t.period = 2 * rate / (16.351597831287414 * std::pow (2.0, settings.semitones / 12));
            t.decay = -tuning.regenHz * std::log (std::max (1.0e-9, tuning.regenTop * std::sin (pi / 2 * settings.regen)));
            t.soften = settings.soften * settings.soften * settings.soften / 2;
            t.comb = settings.comb;
            t.sign = settings.flip ? -1 : 1;
            t.travel = settings.travel * settings.travel;
            t.gap = settings.motion == Motion::through ? settings.gap * tuning.gapShare : 0;
            t.twin = std::min (1.0, settings.wide / tuning.wideFade);
            t.near = std::cos (pi / 4 * settings.wide);
            t.far = std::sin (pi / 4 * settings.wide);
            t.cosine = std::cos (tuning.wideTurn * settings.wide);
            t.sine = std::sin (tuning.wideTurn * settings.wide);

            const auto& stack = stacks[(size_t) std::clamp (settings.stack, 0, numStacks - 1)];

            for (size_t i = 0; i < maxStrands; ++i)
            {
                t.ratio[i] = 1 / (stack[i] * (1 + settings.spread * (std::pow (2.0, tuning.spreadCents[i] / 1200) - 1)));
                t.gain[i] = std::sqrt (std::clamp (settings.strands - (double) i, 0.0, 1.0));
            }

            return t;
        }

        // Glides the knobs, moves the wave and works out delay and gain of every read
        void move (const Target& to, double phase)
        {
            auto slide = [this] (double& v, double t) { v = settled ? v + glide * (t - v) : t; };
            slide (knobs.period, to.period);
            slide (knobs.decay, to.decay);
            slide (knobs.soften, to.soften);
            slide (knobs.comb, to.comb);
            slide (knobs.sign, to.sign);
            slide (knobs.travel, to.travel);
            slide (knobs.gap, to.gap);
            slide (knobs.twin, to.twin);
            slide (knobs.near, to.near);
            slide (knobs.far, to.far);
            slide (knobs.cosine, to.cosine);
            slide (knobs.sine, to.sine);

            for (size_t i = 0; i < maxStrands; ++i) slide (knobs.ratio[i], to.ratio[i]);

            // loop gains and level cost an exp each: only while a knob glides
            if (! settled || knobs.period != gainPeriod || knobs.decay != gainDecay || knobs.ratio != gainRatio)
            {
                gainPeriod = knobs.period;
                gainDecay = knobs.decay;
                gainRatio = knobs.ratio;

                for (size_t i = 0; i < maxStrands; ++i)
                    regenGain[i] = std::exp (-knobs.period * knobs.ratio[i] / (2 * rate) * knobs.decay);

                // one level for all strands, from the loop gain of the first
                level = std::pow (1 - regenGain[0], tuning.levelPower);
            }

            const bool walk = settings.motion == Motion::walk;
            split = settings.motion == Motion::through;
            // starts in the middle, on its way up
            const double corner = phase + 0.25 - std::floor (phase + 0.25), there = 1 - std::abs (2 - 4 * corner);
            auto ease = [this] (double& v, double t) { v = settled ? v + lag * (t - v) : t; };
            ease (wave, there);

            if (walk)
            {
                const double way = settings.path == Path::there ? 3 * (there + 1) / 2 : settings.path == Path::up ? 4 * phase : 4 * (1 - phase);
                std::array<double, maxStrands> open {};
                double total = 0;

                for (size_t i = 0; i < maxStrands; ++i)
                    total += open[i] = window ((double) i - (settings.strands - 1) - settings.travel * way);

                for (size_t i = 0; i < maxStrands; ++i)
                    if (settled) share[i] += step * (open[i] / std::sqrt (total) - share[i]);
                    else share[i] = open[i] / std::sqrt (total);
            }
            else
            {
                double total = 0;
                for (size_t i = 0; i < maxStrands; ++i) total += to.gain[i];
                for (size_t i = 0; i < maxStrands; ++i) slide (share[i], to.gain[i] / std::sqrt (total));
            }

            // Shortest delay that is already in the memory behind Soften
            const double shortest = 2 * softenStep + 2, longest = (double) mask - 8, moving = walk ? 0.0 : knobs.travel * wave;

            for (size_t i = 0; i < maxStrands; ++i)
            {
                const double base = knobs.period * knobs.ratio[i];
                now.still[i] = std::clamp (base + knobs.gap * (base - tuning.gapFrom) - 1, shortest, longest);
                now.plus[i] = std::clamp (base + moving * (base - tuning.travelFrom) - 1, shortest, longest);
                now.minus[i] = std::clamp (base - moving * (base - tuning.travelFrom) - 1, shortest, longest);
            }

            if (untilShelf == 0)
                shelf.set (2 * pi * std::min (tuning.shelfRatio / (knobs.period * knobs.ratio[0]), tuning.shelfTop / (2 * rate)), std::max (tuning.shelfFloor, 1 - regenGain[0]));

            untilShelf = untilShelf == 0 ? 15 : untilShelf - 1;

            if (! settled) before = now;
            settled = true;
        }

        // Share of a strand at a distance from where the walk stands, round the stack
        double window (double distance) const
        {
            distance = std::abs (distance - maxStrands * std::round (distance / maxStrands));
            return std::sqrt (std::max (0.0, 1 - tuning.windowSlope * distance));
        }

        // Memory at a delay between two samples (cubic through four points, smooth at the points)
        double read (const Strand& s, size_t at, double delay) const
        {
            const auto whole = (size_t) delay;
            const double f = delay - (double) whole;
            const double a = s.memory[(at - whole + 1) & mask], b = s.memory[(at - whole) & mask],
                         c = s.memory[(at - whole - 1) & mask], d = s.memory[(at - whole - 2) & mask];
            return b + f * 0.5 * (c - a + f * (2 * a - 5 * b + 4 * c - d + f * (3 * (b - c) + d - a)));
        }

        double limit (double v) const
        {
            const double u = v / tuning.limitLevel;
            return v / std::sqrt (1 + u * u);
        }

        // Three points, the outer ones softenStep away: waits softenStep samples
        double softened (std::array<double, 16>& past, unsigned at, double v) const
        {
            past[at & 15] = v;
            const auto step = (unsigned) softenStep;
            return past[(at - step) & 15] * (1 - knobs.soften) + (past[at & 15] + past[(at - 2 * step) & 15]) * knobs.soften / 2;
        }

        // One sample of the base rate, both sides together: the loops of a pair meet
        void tick (float* const* audio, int channels, int n)
        {
            for (int phase = 0; phase < 2; ++phase)
            {
                std::array<double, 2> in {}, wet {};

                for (int c = 0; c < channels; ++c)
                    in[(size_t) c] = sides[(size_t) c].raise (audio[c][n], phase);

                for (size_t i = 0; i < maxStrands; ++i)
                    comb (i, channels, phase, in, wet);

                for (int c = 0; c < channels; ++c)
                {
                    const auto k = (size_t) c;
                    const double out = sides[k].lower (in[k] + knobs.comb * (wet[k] / 2 - in[k]), phase);
                    if (phase == 1) audio[c][n] = (float) sides[k].out;
                    else sides[k].out = out;
                }
            }
        }

        // One strand on both sides: line + delayed line. The loop runs at the
        // delay of the wave; the twin is a second read, only heard
        void comb (size_t i, int channels, int phase, const std::array<double, 2>& in, std::array<double, 2>& wet)
        {
            const bool walk = settings.motion == Motion::walk;

            if (share[i] < 1.0e-6 && ! walk)   // the walk comes back to strands that still ring
            {
                for (int c = 0; c < channels; ++c)
                    if (auto& s = sides[(size_t) c].strands[i]; ! s.silent) s.clear();

                return;
            }

            const double mix = phase == 0 ? 0.5 : 1.0;   // the moment between two samples of the base rate
            const double wait = 2 * softenStep;          // Soften has already waited this long
            const size_t at = write + (size_t) phase;
            const double turn = knobs.sign * regenGain[i], flipped = (1 - knobs.sign) / 2;
            const double still = before.still[i] + mix * (now.still[i] - before.still[i]) - wait,
                         plus = before.plus[i] + mix * (now.plus[i] - before.plus[i]) - wait,
                         minus = before.minus[i] + mix * (now.minus[i] - before.minus[i]) - wait;
            struct Taps { double line = 0, still = 0, plus = 0, minus = 0, loop = 0; };
            std::array<Taps, 2> taps {};

            for (size_t k = 0; k < (size_t) channels; ++k)
            {
                auto& s = sides[k].strands[i];
                auto& t = taps[k];
                s.silent = false;
                const auto& f = shelf;
                const double shelved = f.b0 * in[k] + s.z1;
                s.z1 = f.b1 * in[k] - f.a1 * shelved + s.z2;
                s.z2 = f.b2 * in[k] - f.a2 * shelved;
                t.line = level * shelved;
                s.memory[at & mask] = (float) softened (s.soft2, (unsigned) at, softened (s.soft1, (unsigned) at, t.line + s.loop));
                t.plus = read (s, at, plus);
                t.minus = knobs.twin > 0 ? read (s, at, minus) : t.plus;
                t.still = split ? read (s, at, still) : 0.0;
                t.loop = t.plus;
            }

            if (channels == 2)   // every second strand turns the other way
            {
                const double l = taps[0].loop, r = taps[1].loop, sine = i % 2 == 0 ? knobs.sine : -knobs.sine;
                taps[0].loop = knobs.cosine * l + sine * r;
                taps[1].loop = knobs.cosine * r - sine * l;
            }

            const double ahead = 1 - knobs.twin / 2, behind = knobs.twin / 2;   // the strand and its twin

            // the output takes the loop now and as it is, the memory one sample later through the limit
            for (size_t k = 0; k < (size_t) channels; ++k)
            {
                const double back = turn * taps[k].loop;
                sides[k].strands[i].loop = limit (back);
                taps[k].line += back;
            }

            for (size_t k = 0; k < (size_t) channels; ++k)
            {
                const auto& t = taps[k];
                const auto& o = taps[channels - 1 - k];
                const double across = channels == 1 ? 0.0 : k == 0 ? knobs.far : -knobs.far;
                const double line = knobs.near * t.line + across * (ahead - behind) * o.line;
                const double moved = knobs.near * (ahead * t.plus + behind * t.minus) + across * (ahead * o.plus - behind * o.minus);
                const double fixed = split ? knobs.near * t.still + across * (ahead - behind) * o.still : moved;
                wet[k] += share[i] * (split ? flipped * (fixed - moved) + (1 - flipped) * (line + (fixed + moved) / 2) : line + knobs.sign * moved);
            }
        }
    };
}
