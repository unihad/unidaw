#pragma once

// Signal path of the built-in "Flank" (stereo doubler) without engine or
// JUCE dependencies (the plugin in Flank.cpp wraps it; an offline harness
// can run it on raw samples).
//
//   left + right -> input -> high pass (1 Hz) -> treble up -> clipper (4x) -> treble down
//      -> tone low passes (4x) -> tone bells -> delay line -> left copy, a little sharp or flat
//                            -> right copy, the same amount the other way
//      -> width -> output -> blend with the dry input -> out
//
// A copy is read from the delay line with a delay that grows or shrinks all
// the time: that shifts its pitch by a few cents. At the end of its range
// the copy has to jump back. The jump goes to the place in the signal that
// looks most like the current one (correlation search), so the crossfade
// between the two joins whole periods of a note. The dry input passes
// untouched and in stereo.

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace dawd::flank
{
    constexpr double pi = 3.14159265358979323846;

    enum class Voice { rough, close, open };

    // Settings of the knobs
    struct Settings
    {
        Voice voice = Voice::rough;
        double spread = 1.0;       // 1 = the detune of the voice, 0 = none, 2 = double
        double inputDb = 0.0;
        double width = 1.0;        // 0 = both copies in the middle, 1 = hard left and right
        double outputDb = 0.0;     // of the copies
        double blend = 1.0;        // 0 dry .. 1 copies
    };

    // Numbers of a voice. The left copy jumps when its delay passes `left`,
    // the right one when it passes `right`; a jump is `least` .. `most` long.
    struct VoiceNumbers
    {
        double cents;              // left copy; the right one gets the opposite
        double leftMs, rightMs, leastMs, mostMs, fadeMs;
        bool treble;               // treble up before the clipper and down after it
        bool plainRead;            // straight line between two samples: a little grit
        double clipUp, clipDown, clipKnee;   // limit above and below zero, half the width of the bend
        bool smoothKnee = false;   // the bend starts and ends gently instead of at once
    };

    // How the delay line is read and how a jump is found
    struct Reading
    {
        int half = 4;                                // samples on each side of the read point
        double knee = 10.82, corner = 0.834;         // Kaiser window and corner of the read kernel
        double windowMs = 23.0;                      // stretch of signal compared for a jump
        double longJumps = 0.1;                      // how much a long jump is preferred over a short one
        double alike = 0.05;                         // below this nothing matches (silence): longest jump
    };

    struct Bell { double hz, db, q; };
    struct Corner { double hz, q; };

    // Every measured or fitted number in one place
    struct Tuning
    {
        std::array<VoiceNumbers, 3> voices { {
            {  9.0, 17.24, 40.41,  9.5, 19.82, 20.0, true,  true,  0.6696, 0.6322, 0.0222 },
            {  9.0,  2.32, 38.96,  6.5, 13.31, 20.0, true,  false, 0.6696, 0.6322, 0.0222 },
            { -5.0, 45.42,  7.36, 20.6, 39.82,  6.0, false, false, 0.6687, 0.6611, 0.0220 } } };

        double trebleLowHz = 2392.0, trebleHighHz = 9385.0;   // zero and pole of the treble shelf
        // The tone filter is fixed in samples: at another sample rate it
        // moves along, so a higher rate is flatter in what one can hear. Its
        // low passes run at the 4x rate of the clipper: no zero at the top of
        // the band, so 21 kHz still comes through at 44.1 kHz.
        double toneRate = 44100.0, toneDb = 2.4906;
        std::array<Bell, 3> bells { { { 7935.6, 1.5347, 0.2978 }, { 9623.2, -2.6031, 0.8731 }, { 16658.6, 4.1934, 0.7132 } } };
        std::array<Corner, 2> corners { { { 16306.3, 0.5761 }, { 15143.3, 1.1922 } } };
        Reading reading;
        double kneeGrowth = 2.0;   // the bend gets wider with Input: times its gain (up to 6 dB) to this power
        double lowCutHz = 1.0;     // first-order high pass in front of the clipper: no DC in the copies
        // Corners of the 4x filters around the clipper, in sample rates. The
        // way up takes off a little from 18 kHz, so loud treble reaches the
        // clipper softer; the way down stays open to 21 kHz.
        double upCorner = 0.475, downCorner = 0.52;
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }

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

        void set (double n0, double n1, double n2, double d0, double d1, double d2)
        {
            b0 = n0 / d0;
            b1 = n1 / d0;
            b2 = n2 / d0;
            a1 = d1 / d0;
            a2 = d2 / d0;
        }

        void setBell (const Bell& b, double rate)
        {
            const double w = 2.0 * pi * std::min (b.hz / rate, 0.49), a = std::pow (10.0, b.db / 40.0);
            const double al = std::sin (w) / (2.0 * b.q), c = -2.0 * std::cos (w);
            set (1.0 + al * a, c, 1.0 - al * a, 1.0 + al / a, c, 1.0 - al / a);
        }

        void setLowPass (const Corner& l, double rate)
        {
            const double w = 2.0 * pi * std::min (l.hz / rate, 0.49), al = std::sin (w) / (2.0 * l.q), c = std::cos (w);
            set ((1.0 - c) / 2.0, 1.0 - c, (1.0 - c) / 2.0, 1.0 + al, -2.0 * c, 1.0 - al);
        }
    };

    // Clipper around process(): 4x up, treble up, curve, treble down, 4x down.
    // The delay of the two filters is whole samples. Their corners are in
    // sample rates: above 0.5 on the way up, mirror images of the treble
    // reach the curve too, so loud treble hits the limit sooner. Each filter
    // has 4 * phaseTaps taps at the 4x rate: more taps keep the top flat
    // closer to the corner.
    template <int phaseTaps>
    class DriveOf
    {
    public:
        static constexpr int latencySamples = phaseTaps;

        void prepare (double sampleRate, double trebleLowHz, double trebleHighHz, double upCorner = 0.48, double downCorner = 0.48)
        {
            const double f = 2.0 * os * sampleRate, z = 2.0 * pi * trebleLowHz, p = 2.0 * pi * trebleHighHz;
            // (1 + s / z) / (1 + s / p), gain 1 at the bottom; the way back is the exact inverse
            const double n0 = 1.0 + f / z, n1 = 1.0 - f / z, d0 = 1.0 + f / p, d1 = 1.0 - f / p;
            up.set (n0, n1, 0.0, d0, d1, 0.0);
            down.set (d0, d1, 0.0, n0, n1, 0.0);
            upFir = lowPass (upCorner, (double) os);
            downFir = lowPass (downCorner, 1.0);
            reset();
        }

        void reset()
        {
            in.fill (0.0);
            out.fill (0.0);
            up.s1 = up.s2 = down.s1 = down.s2 = 0.0;
            inPos = outPos = 0;
        }

        double process (const VoiceNumbers& v, double x)
        {
            return process (v, x, [] (double y) { return y; });
        }

        // after: a filter at the 4x rate behind the curve, in front of the way down
        template <typename After>
        double process (const VoiceNumbers& v, double x, After&& after)
        {
            in[(size_t) inPos] = x;
            double y = 0.0;

            for (int p = 0; p < os; ++p)
            {
                double u = 0.0;

                for (int k = 0; k < phaseTaps; ++k)
                    u += upFir[(size_t) (p + k * os)] * in[(size_t) ((inPos - k) & (phaseTaps - 1))];

                out[(size_t) outPos] = after (v.treble ? down.process (curve (v, up.process (u))) : curve (v, u));

                if (p == 0)
                    for (int k = 0; k < taps; ++k)
                        y += downFir[(size_t) k] * out[(size_t) ((outPos - k) & (taps - 1))];

                outPos = (outPos + 1) & (taps - 1);
            }

            inPos = (inPos + 1) & (phaseTaps - 1);
            return y;
        }

    private:
        static constexpr int os = 4, taps = os * phaseTaps;

        // Straight up to a narrow knee, then flat; the two halves differ a little
        static double curve (const VoiceNumbers& v, double x)
        {
            const double limit = x > 0.0 ? v.clipUp : v.clipDown, over = std::abs (x) - (limit - v.clipKnee);

            if (over <= 0.0)
                return x;

            double y = limit;

            if (const double bend = 2.0 * v.clipKnee; over < bend)
            {
                const double t = over / bend;
                y = std::abs (x) - (v.smoothKnee ? bend * t * t * t * (1.0 - 0.5 * t) : over * over / (2.0 * bend));
            }

            return x > 0.0 ? y : -y;
        }

        // Windowed sinc (Blackman-Harris), centre at taps / 2
        static std::array<double, (size_t) taps> lowPass (double cornerRate, double gain)
        {
            std::array<double, (size_t) taps> h {};
            double sum = 0.0;

            for (int i = 0; i < taps; ++i)
            {
                const double corner = cornerRate / os, x = i - taps / 2, w = 2.0 * pi * i / taps;
                const double win = 0.35875 - 0.48829 * std::cos (w) + 0.14128 * std::cos (2.0 * w) - 0.01168 * std::cos (3.0 * w);
                h[(size_t) i] = win * (x == 0.0 ? 2.0 * corner : std::sin (2.0 * pi * corner * x) / (pi * x));
                sum += h[(size_t) i];
            }

            for (auto& c : h)
                c *= gain / sum;

            return h;
        }

        std::array<double, (size_t) phaseTaps> in {};
        std::array<double, (size_t) taps> out {}, upFir {}, downFir {};
        Biquad up, down;
        int inPos = 0, outPos = 0;
    };

    using Drive = DriveOf<32>;        // 128 taps

    // The delay line and its two read points. The line is fed with the signal
    // behind Drive, so a delay counts from the input of Drive.
    class Copies
    {
    public:
        // latency: samples the signal is late in the line (the Drive in front of it)
        void prepare (double sampleRate, const Reading& r, const VoiceNumbers& v, int latency = Drive::latencySamples)
        {
            rate = sampleRate;
            lateBy = latency;
            reading = r;
            coarse = std::max (1, (int) std::lround (rate / 5500.0));
            window = (int) (reading.windowMs * 0.001 * rate);
            int size = 1;

            while (size < 0.12 * rate + 2 * window)
                size *= 2;

            line.assign ((size_t) size, 0.0);
            rough.assign ((size_t) size, 0.0);
            mask = size - 1;
            buildKernel();
            reset (v);
        }

        void reset (const VoiceNumbers& v)
        {
            std::fill (line.begin(), line.end(), 0.0);
            std::fill (rough.begin(), rough.end(), 0.0);
            write = 0;
            sum = 0.0;
            place (v, true);
        }

        bool ready() const { return ! line.empty(); }

        // Another voice: both copies cross over to its start
        void change (const VoiceNumbers& v) { place (v, false); }

        // The same voice with other delays: a copy goes on where it is, and
        // only crosses over when it is far outside its new range
        void move (const VoiceNumbers& v)
        {
            const double ms = 0.001 * rate;

            for (size_t c = 0; c < copies.size(); ++c)
            {
                auto& p = copies[c];
                p.edge = (c == 0 ? v.leftMs : v.rightMs) * ms;
                const double inside = p.high ? p.edge - p.delay : p.delay - p.edge;

                if (p.left == 0 && (inside < -ms || inside > (v.mostMs + 1.0) * ms))
                    jumpTo (p, startOf (c, v), v);
            }
        }

        void push (double x)
        {
            write = (write + 1) & mask;
            sum += x - line[(size_t) ((write - coarse) & mask)];
            line[(size_t) write] = x;
            rough[(size_t) write] = sum;
        }

        // Next sample of the left (0) or right (1) copy; slope: samples its delay grows per sample
        double next (size_t c, const VoiceNumbers& v, double slope) { return next (copies[c], v, slope); }

    private:
        // One read point; during a jump `from` fades out
        struct Copy
        {
            double delay = 0.0, from = 0.0, edge = 0.0;
            int fade = 0, left = 0;
            bool high = false;     // the edge is the long end of the range
        };

        static constexpr int kernelPhases = 256;

        // The two ends of the voice. A start always sounds the same: the left
        // copy begins behind a jump, the right one half-way, so they do not
        // jump together.
        void place (const VoiceNumbers& v, bool atOnce)
        {
            const double ms = 0.001 * rate;

            for (size_t c = 0; c < copies.size(); ++c)
            {
                auto& p = copies[c];
                p.high = (v.cents > 0.0) == (c == 1);
                p.edge = (c == 0 ? v.leftMs : v.rightMs) * ms;
                const double start = startOf (c, v);

                if (atOnce)
                {
                    p.delay = p.from = start;
                    p.left = 0;
                }
                else
                {
                    jumpTo (p, start, v);
                }
            }
        }

        double startOf (size_t c, const VoiceNumbers& v) const
        {
            return copies[c].edge + (copies[c].high ? -1.0 : 1.0) * v.mostMs * 0.001 * rate * (c == 0 ? 1.0 : 0.5);
        }

        void jumpTo (Copy& p, double delay, const VoiceNumbers& v)
        {
            p.from = p.delay;
            p.delay = delay;
            p.fade = p.left = std::max (1, (int) (v.fadeMs * 0.001 * rate));
        }

        double next (Copy& p, const VoiceNumbers& v, double slope)
        {
            p.delay += slope;
            p.from += slope;

            // the middle of the fade sits on the edge
            const double ahead = 0.5 * std::abs (slope) * v.fadeMs * 0.001 * rate;

            if (p.left == 0 && (p.high ? p.delay >= p.edge - ahead : p.delay <= p.edge + ahead))
                jumpTo (p, p.delay + (p.high ? -1.0 : 1.0) * findJump (p, v), v);

            const double y = read (p.delay, v.plainRead);

            if (p.left == 0)
                return y;

            const double old = (double) p.left-- / p.fade;
            return y + (read (p.from, v.plainRead) - y) * old;
        }

        // Length of the jump in samples: where the signal looks most like now.
        // First on the smoothed line in coarse steps, then exactly around the best.
        int findJump (const Copy& p, const VoiceNumbers& v) const
        {
            const auto& t = reading;
            const int most = (int) std::lround (v.mostMs * 0.001 * rate), least = (int) std::lround (v.leastMs * 0.001 * rate);
            const int sign = p.high ? -1 : 1, now = (int) std::lround (p.delay);
            // centred on the read point as far as the line already knows what comes
            const int later = std::clamp (std::min (now, now + sign * most) - 1, 0, window / 2), newest = now - later;
            double best = t.alike;
            int jump = most;

            for (int lag = most; lag >= least; lag -= coarse)
            {
                const double s = likeness (rough, newest, sign * lag, coarse) * (1.0 - t.longJumps * (most - lag) / most);

                if (s > best)
                {
                    best = s;
                    jump = lag;
                }
            }

            if (best <= t.alike)
                return most;

            const int middle = jump;
            best = -1.0;

            for (int lag = std::max (least, middle - coarse); lag <= std::min (most, middle + coarse); ++lag)
                if (const double s = likeness (line, newest, sign * lag, 2); s > best)
                {
                    best = s;
                    jump = lag;
                }

            return jump;
        }

        // Correlation (-1..1) of two stretches, `lag` apart
        double likeness (const std::vector<double>& from, int newest, int lag, int step) const
        {
            double ab = 0.0, aa = 0.0, bb = 0.0;

            for (int i = 0; i < window; i += step)
            {
                const double a = from[(size_t) ((write - newest - i) & mask)], b = from[(size_t) ((write - newest - lag - i) & mask)];
                ab += a * b;
                aa += a * a;
                bb += b * b;
            }

            return aa > 1e-12 && bb > 1e-12 ? ab / std::sqrt (aa * bb) : 0.0;
        }

        double read (double delay, bool plain) const
        {
            const int half = reading.half;
            const double d = std::max ((double) half, delay - lateBy);
            const int whole = (int) d;
            const double part = d - whole;
            auto at = [this, whole] (int k) { return line[(size_t) ((write - whole - k) & mask)]; };

            if (plain)
                return at (0) + (at (1) - at (0)) * part;

            const double phase = part * kernelPhases;
            const int row = std::min ((int) phase, kernelPhases - 1);
            const double f = phase - row;
            const double* a = kernel.data() + row * 2 * half;
            const double* b = a + 2 * half;
            double y = 0.0;

            for (int k = 0; k < 2 * half; ++k)
                y += (a[k] + (b[k] - a[k]) * f) * at (k - half + 1);

            return y;
        }

        static double bessel (double x)
        {
            double sumOf = 1.0, term = 1.0;

            for (int k = 1; k < 40; ++k)
            {
                term *= (x / (2.0 * k)) * (x / (2.0 * k));
                sumOf += term;
            }

            return sumOf;
        }

        // Read kernel: sinc under a Kaiser window, one row per fraction of a sample
        void buildKernel()
        {
            const int half = reading.half;
            kernel.assign ((size_t) ((kernelPhases + 1) * 2 * half), 0.0);

            for (int row = 0; row <= kernelPhases; ++row)
            {
                double* h = kernel.data() + row * 2 * half;
                double total = 0.0;

                for (int k = 0; k < 2 * half; ++k)
                {
                    const double x = k - half + 1 - (double) row / kernelPhases, u = x / half, s = pi * reading.corner * x;
                    h[k] = (std::abs (s) < 1e-9 ? 1.0 : std::sin (s) / s) * bessel (reading.knee * std::sqrt (std::max (0.0, 1.0 - u * u)));
                    total += h[k];
                }

                for (int k = 0; k < 2 * half; ++k)
                    h[k] /= total;
            }
        }

        double rate = 44100.0;
        Reading reading;
        std::vector<double> line, rough;       // the processed signal, and its running sum over `coarse` samples
        std::vector<double> kernel;            // one row of 2 * half per fraction of a sample
        int mask = 0, write = 0, coarse = 8, window = 1014, lateBy = Drive::latencySamples;
        double sum = 0.0;
        std::array<Copy, 2> copies {};
    };

    class Processor
    {
    public:
        // The copies are late on purpose, the dry input is not: no latency to report
        void prepare (double sampleRate)
        {
            rate = sampleRate;
            const auto& t = tuning();
            drive.prepare (rate, t.trebleLowHz, t.trebleHighHz, t.upCorner, t.downCorner);

            for (size_t i = 0; i < t.bells.size(); ++i)
                tone[i].setBell (t.bells[i], t.toneRate);

            for (size_t i = 0; i < t.corners.size(); ++i)
                lowPasses[i].setLowPass (t.corners[i], 4.0 * t.toneRate);

            copies.prepare (rate, t.reading, numbers(), Drive::latencySamples);
            lowCut = std::exp (-2.0 * pi * t.lowCutHz / rate);
            reset();
        }

        void reset()
        {
            copies.reset (numbers());
            drive.reset();
            cutIn = cutOut = 0.0;

            for (auto& b : tone)
                b.s1 = b.s2 = 0.0;

            for (auto& b : lowPasses)
                b.s1 = b.s2 = 0.0;
        }

        void setSettings (const Settings& s)
        {
            const bool moved = s.voice != settings.voice;
            settings = s;

            if (moved && copies.ready())
                copies.change (numbers());
        }

        void process (float* const* data, int numChannels, int numSamples)
        {
            if (numChannels < 1 || ! copies.ready())
                return;

            auto v = numbers();
            const double ratio = std::exp2 (v.cents * std::clamp (settings.spread, 0.0, 2.0) / 1200.0);
            const std::array<double, 2> slope { 1.0 - ratio, 1.0 - 1.0 / ratio };
            const double in = dbToGain (settings.inputDb), toneGain = dbToGain (tuning().toneDb);
            const double mix = std::clamp (settings.blend, 0.0, 1.0) * pi / 2.0, dry = std::cos (mix);
            const double wet = std::sin (mix) * dbToGain (settings.outputDb);
            const double side = std::clamp (settings.width, 0.0, 1.0);
            const double own = wet * (0.5 + 0.5 * side), other = wet * (0.5 - 0.5 * side);
            v.clipKnee *= std::pow (std::min (in, 2.0), tuning().kneeGrowth);
            float* left = data[0];
            float* right = numChannels > 1 ? data[1] : nullptr;

            for (int i = 0; i < numSamples; ++i)
            {
                const double l = left[i], r = right != nullptr ? (double) right[i] : l;
                const double m = 0.5 * (l + r) * in;
                cutOut = m - cutIn + lowCut * cutOut;
                cutIn = m;
                double x = drive.process (v, cutOut, [this] (double y)
                {
                    for (auto& b : lowPasses)
                        y = b.process (y);

                    return y;
                });

                for (auto& b : tone)
                    x = b.process (x);

                copies.push (x * toneGain);
                const double a = copies.next (0, v, slope[0]), b = copies.next (1, v, slope[1]);

                if (right != nullptr)
                {
                    left[i] = (float) (dry * l + own * a + other * b);
                    right[i] = (float) (dry * r + own * b + other * a);
                }
                else
                {
                    left[i] = (float) (dry * l + 0.5 * wet * (a + b));
                }
            }
        }

    private:
        const VoiceNumbers& numbers() const { return tuning().voices[(size_t) settings.voice]; }

        double rate = 44100.0;
        Settings settings;
        Drive drive;
        double lowCut = 1.0, cutIn = 0.0, cutOut = 0.0;   // high pass: coefficient, last input, last output
        std::array<Biquad, 3> tone {};        // bells
        std::array<Biquad, 2> lowPasses {};   // at the 4x rate, inside the drive
        Copies copies;
    };
}
