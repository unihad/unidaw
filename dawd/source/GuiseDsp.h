#pragma once

// Signal path of the built-in "Guise" (pitch and throat shifter for one
// voice) without engine or JUCE dependencies (the plugin in Guise.cpp wraps
// it; an offline harness can run it on raw samples).
//
//   input -> pitch tracker -> grains, one per period -> new spacing (pitch)
//         -> squeezed or stretched grains (throat) -> tone -> grit -> low cut
//         -> blend with the dry input -> out
//
// Each channel runs on its own. The tracker finds the period of the note
// (about 62 to 620 Hz; above that it takes two or three periods). Around
// each period peak a grain is cut out with a flat-topped window, so the
// grains of one note add up to the input again. Laid out closer together
// the grains raise the pitch, further apart they lower it, while the sound
// of each grain - the throat - stays. Squeezing a grain in time moves the
// throat up, stretching it moves it down. Without a note (noise, silence,
// very low notes) the grains keep a fixed spacing and the input passes.
// Mode Snap moves the note to the nearest semitone first, mode Fixed sings
// every note at one pitch.

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace dawd::guise
{
    constexpr double pi = 3.14159265358979323846;

    enum class Mode { free, snap, fixed };

    // Settings of the knobs
    struct Settings
    {
        double shift = 0.0;        // semitones, -12 .. 12
        double throat = 0.0;       // semitones, -12 .. 12
        double grit = 0.0;         // 0 .. 10
        double blend = 1.0;        // 0 dry .. 1 shifted
        Mode mode = Mode::free;
        bool follow = false;       // the throat moves with the pitch
    };

    // Every measured or fitted number in one place
    struct Tuning
    {
        // Tracker
        double lowestHz = 62.0, highestHz = 620.0;
        double voicedBelow = 0.2;          // normalised difference of a period below this: a note
        double hopSeconds = 0.0058;        // one period estimate per hop
        double plainSeconds = 0.0058;      // spacing of the grains without a note
        double snapReach = 0.25;           // a grain centre may move this part of a period to the next peak
        int centreOn = 3;                  // 0 highest sample, 1 lowest, 2 largest step up, 3 no search (steps by the period)
        double centreShift = 0.0;          // grain centre this part of a period after the found place

        // Grains: flat top, cosine sides; `taper` of a period on each side
        double taper = 0.7591;
        double fixedHz = 261.6256;         // mode Fixed at shift 0
        double snapRefHz = 440.0;

        // Tone of the shifted path: FIR (filled in by tone()), then grit and low cut
        double lowCutHz = 23.0;

        // Grit: two soft limits in a row with a slow DC coupling between them.
        // Gain before the first one rises `preDbPerGrit` per knob step, the
        // gain after the second one starts at `postDb` and falls `postDbPerGrit`.
        double preDbPerGrit = 3.2955, postDb = 4.7052, postDbPerGrit = -1.5986;
        double offset = 0.3035, square = -0.0230;          // first limit: bias and a quadratic part
        double ceilUp = 2.6930, ceilDown = 2.7632, knee = 1.2733;
        double between = 0.4772;                           // gain between the limits
        double ceil2 = 0.5231, knee2 = 4.0579;              // second limit
        double couple = 1.5907, coupleHz = 5.0;            // DC taken out between them (times its level)
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    // Tone of the shifted path at 44.1 kHz: a slight lift up to 10 kHz and a
    // roll-off above 16 kHz; 7.12 samples late, `toneLate` counts the 7.
    inline const std::array<double, 15>& tone()
    {
        static const std::array<double, 15> taps { {
            -0.002674334, 0.003603164, -0.004937136, 0.005070097, 0.012508241, -0.091685484, 0.028473377, 0.923740833,
            0.258045133, -0.154436991, 0.023176847, -0.004762759, 0.004868079, -0.004314349, 0.003325283 } };
        return taps;
    }
    constexpr int toneLate = 7;

    // Windowed sinc for reading between samples: table over 0 .. halfWidth zero crossings
    struct Kernel
    {
        static constexpr int halfWidth = 8, steps = 128;
        std::array<double, halfWidth * steps + 2> table {};

        Kernel()
        {
            const double beta = 8.0;
            auto bessel = [] (double x) {
                double sum = 1.0, term = 1.0;
                for (int k = 1; k < 30; ++k) { term *= (x / (2.0 * k)) * (x / (2.0 * k)); sum += term; }
                return sum;
            };
            const double norm = bessel (beta);
            for (int i = 0; i < (int) table.size(); ++i)
            {
                const double x = (double) i / steps;
                const double r = x / halfWidth;
                const double win = r < 1.0 ? bessel (beta * std::sqrt (1.0 - r * r)) / norm : 0.0;
                table[(size_t) i] = (x == 0.0 ? 1.0 : std::sin (pi * x) / (pi * x)) * win;
            }
        }

        double at (double x) const
        {
            x = std::abs (x) * steps;
            const int i = (int) x;
            if (i >= halfWidth * steps) return 0.0;
            const double f = x - i;
            return table[(size_t) i] + f * (table[(size_t) i + 1] - table[(size_t) i]);
        }
    };

    inline const Kernel& kernel()
    {
        static const Kernel k;
        return k;
    }

    // Second-order Butterworth high pass (direct form I)
    struct LowCut
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;

        void set (double hz, double rate)
        {
            const double w = 2.0 * pi * hz / rate, al = std::sin (w) / std::sqrt (2.0), c = std::cos (w), a0 = 1.0 + al;
            b0 = (1.0 + c) / 2.0 / a0; b1 = -(1.0 + c) / a0; b2 = b0; a1 = -2.0 * c / a0; a2 = (1.0 - al) / a0;
        }

        void reset() { x1 = x2 = y1 = y2 = 0.0; }

        double process (double x)
        {
            const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = x; y2 = y1; y1 = y;
            return y;
        }
    };

    class Processor
    {
    public:
        void setSettings (const Settings& s) { settings = s; }

        // Samples the output is late against the input (the host makes up for it)
        int latencySamples() const { return latencyAt (rate); }
        // The latency is a whole number of 1024 samples: routed through the matrix,
        // a module that is late by more than one block is made up for only in
        // whole blocks (seen in the render: 3078 made up as 3072). The grains
        // need a look ahead of about 70 ms.
        static int latencyAt (double sampleRate)
        {
            const int need = (int) std::round (3072 * sampleRate / 44100.0) + toneLate - 1;
            return (need + 1023) / 1024 * 1024;
        }
        static int lookaheadAt (double sampleRate) { return latencyAt (sampleRate) - (toneLate - 1); }

        void prepare (double sampleRate)
        {
            rate = sampleRate;
            const auto& t = tuning();
            maxLag = (int) std::ceil (rate / t.lowestHz);
            minLag = (int) std::floor (rate / t.highestHz);
            hop = std::max (16, (int) std::round (t.hopSeconds * rate));
            plain = std::max (16.0, t.plainSeconds * rate);
            lookahead = lookaheadAt (rate);
            schedule = lookahead / 2;
            size = 1;
            while (size < 4 * lookahead + 4 * maxLag) size <<= 1;
            for (auto& c : chans) c.init (size);
            lowCut.fill ({});
            for (auto& l : lowCut) l.set (t.lowCutHz, rate);
            dcCoef = 1.0 - std::exp (-2.0 * pi * t.coupleHz / rate);
            reset();
        }

        void reset()
        {
            for (auto& c : chans) c.clear();
            for (auto& l : lowCut) l.reset();
            for (auto& d : toneLine) d.fill (0.0);
            tonePos = 0;
            now = 0;
        }

        void process (float* const* data, int numChannels, int numSamples)
        {
            const int n = std::min (numChannels, 2);
            const auto& t = tuning();
            double pre = 1.0, post = 1.0;
            gritGains (t, pre, post);
            const double blend = std::clamp (settings.blend, 0.0, 1.0);

            for (int i = 0; i < numSamples; ++i)
            {
                for (int c = 0; c < n; ++c)
                {
                    auto& ch = chans[(size_t) c];
                    ch.in[(size_t) (now & (size - 1))] = data[c][i];
                    if (now % hop == 0) track (ch, now);
                    const long long out = now - lookahead;
                    while (ch.nextGrain <= (double) (out + schedule)) grain (ch);
                    const size_t k = (size_t) (out & (size - 1));
                    double wet = ch.acc[k];
                    ch.acc[k] = 0.0;
                    // tone
                    auto& line = toneLine[(size_t) c];
                    line[(size_t) tonePos] = wet;
                    double y = 0.0;
                    const auto& taps = tone();
                    for (int j = 0; j < (int) taps.size(); ++j)
                        y += taps[(size_t) j] * line[(size_t) ((tonePos - j + 16) & 15)];
                    // grit and low cut
                    const double s1 = first (t, pre * y);
                    auto& dc = ch.dc;
                    dc += dcCoef * (s1 - dc);
                    y = lowCut[(size_t) c].process (post * limit (t.between * (s1 - t.couple * dc), t.ceil2, t.knee2));
                    const double dry = ch.in[(size_t) ((now - latencySamples()) & (size - 1))];
                    data[c][i] = (float) ((1.0 - blend) * dry + blend * y);
                }
                tonePos = (tonePos + 1) & 15;
                ++now;
            }
        }

        static double limit (double v, double ceil, double knee)
        {
            return v / std::pow (1.0 + std::pow (std::abs (v / ceil), knee), 1.0 / knee);
        }

        // First limit of the grit stage (the bias is taken out again, so silence stays silent)
        static double first (const Tuning& t, double u)
        {
            auto bend = [&t] (double v) { return limit (v, v >= 0.0 ? t.ceilUp : t.ceilDown, t.knee); };
            return bend (u + t.offset + t.square * u * u) - bend (t.offset);
        }

    private:
        struct Mark { double at; double period; bool voiced; };

        struct Channel
        {
            std::vector<double> in, acc;
            std::vector<double> periods;     // per hop: period in samples, 0 = no note
            std::vector<Mark> marks;         // grain centres in the input, oldest first
            double nextGrain = 0.0;          // output time of the next grain centre
            double dc = 0.0;                 // DC between the two grit limits
            long long lastHop = -1;

            void init (int n)
            {
                in.assign ((size_t) n, 0.0);
                acc.assign ((size_t) n, 0.0);
                periods.assign (512, 0.0);
            }

            void clear()
            {
                std::fill (in.begin(), in.end(), 0.0);
                std::fill (acc.begin(), acc.end(), 0.0);
                std::fill (periods.begin(), periods.end(), 0.0);
                marks.clear();
                nextGrain = 0.0;
                dc = 0.0;
                lastHop = -1;
            }
        };

        Settings settings;
        double rate = 44100.0, plain = 256.0, dcCoef = 0.0;
        int maxLag = 712, minLag = 71, hop = 256, lookahead = 3072, schedule = 1536, size = 16384;
        long long now = 0;
        std::array<Channel, 2> chans;
        std::array<LowCut, 2> lowCut;
        std::array<std::array<double, 16>, 2> toneLine {};
        int tonePos = 0;

        double input (const Channel& ch, long long at) const { return at < 0 ? 0.0 : ch.in[(size_t) (at & (size - 1))]; }

        void gritGains (const Tuning& t, double& pre, double& post) const
        {
            const double g = std::clamp (settings.grit, 0.0, 10.0);
            pre = std::pow (10.0, t.preDbPerGrit * g / 20.0);
            post = std::pow (10.0, (t.postDb + t.postDbPerGrit * g) / 20.0);
        }

        // Period around input time `centre` (difference function, normalised as in
        // the usual tracker); 0 when there is no note.
        double estimate (const Channel& ch, long long centre) const
        {
            const auto& t = tuning();
            const int w = maxLag;
            const long long start = centre - (w + maxLag) / 2;
            if (start < 0) return 0.0;
            std::vector<double> d ((size_t) maxLag + 2, 0.0);
            double run = 0.0;
            int found = -1;
            for (int lag = 1; lag <= maxLag + 1; ++lag)
            {
                double s = 0.0;
                for (int j = 0; j < w; ++j)
                {
                    const double a = input (ch, start + j) - input (ch, start + j + lag);
                    s += a * a;
                }
                run += s;
                d[(size_t) lag] = run > 0.0 ? s * lag / run : 1.0;
                if (found < 0 && lag > minLag + 1 && d[(size_t) lag - 1] < t.voicedBelow && d[(size_t) lag] >= d[(size_t) lag - 1])
                    found = lag - 1;
            }
            if (found < 0 || found > maxLag) return 0.0;
            const double a = d[(size_t) found - 1], b = d[(size_t) found], c = d[(size_t) found + 1];
            const double den = a - 2.0 * b + c;
            return found + (den > 0.0 ? 0.5 * (a - c) / den : 0.0);
        }

        void track (Channel& ch, long long at)
        {
            // the estimate of a hop is for the input `maxLag + 1` samples back, so its window is complete
            const long long centre = at - maxLag - 1;
            const long long h = at / hop;
            ch.periods[(size_t) (h % (long long) ch.periods.size())] = estimate (ch, centre);
            ch.lastHop = h;
        }

        double periodAt (const Channel& ch, long long at) const
        {
            // hop h holds the period at h * hop - maxLag - 1
            long long h = (at + maxLag + 1 + hop / 2) / hop;
            h = std::min (h, ch.lastHop);
            if (h < 0 || ch.lastHop - h >= (long long) ch.periods.size()) return 0.0;
            return ch.periods[(size_t) (h % (long long) ch.periods.size())];
        }

        // Next grain centre in the input after `from`
        Mark nextMark (const Channel& ch, const Mark& from) const
        {
            const auto& t = tuning();
            const double p = periodAt (ch, (long long) std::floor (from.at));
            if (p <= 0.0)
                return { from.at + (from.voiced ? from.period : plain), plain, false };
            if (t.centreOn == 3 && from.voiced)
                return { from.at + p, p, true };
            long long guess = (long long) std::llround (from.at + p);
            const int reach = std::max (1, (int) std::round ((from.voiced ? t.snapReach : 0.5) * p));
            const long long shift = (long long) std::llround (t.centreShift * p);
            guess -= shift;
            long long best = guess;
            double top = -1e30;
            if (t.centreOn != 3 || ! from.voiced)
                for (long long k = guess - reach; k <= guess + reach; ++k)
                {
                    const double v = t.centreOn == 1 ? -input (ch, k) : t.centreOn == 2 ? input (ch, k) - input (ch, k - 1) : input (ch, k);
                    if (v > top) { top = v; best = k; }
                }
            best += shift;
            if ((double) best <= from.at) best = (long long) std::floor (from.at) + 1;
            return { (double) best, p, true };
        }

        void grain (Channel& ch)
        {
            const auto& t = tuning();
            const double s = ch.nextGrain;
            if (ch.marks.empty())
                ch.marks.push_back ({ std::floor (s), plain, false });
            while (ch.marks.back().at < s + maxLag)
                ch.marks.push_back (nextMark (ch, ch.marks.back()));
            // the grain centre nearest to the output time
            size_t best = 0;
            for (size_t i = 1; i < ch.marks.size(); ++i)
                if (std::abs (ch.marks[i].at - s) < std::abs (ch.marks[best].at - s)) best = i;
            const Mark m = ch.marks[best];
            // forget centres that no later grain can pick
            if (best > 2) ch.marks.erase (ch.marks.begin(), ch.marks.begin() + (long) best - 2);

            double ratio = 1.0;
            if (m.voiced)
            {
                const double hz = rate / m.period;
                if (settings.mode == Mode::free)
                    ratio = std::pow (2.0, settings.shift / 12.0);
                else if (settings.mode == Mode::snap)
                {
                    const double note = std::round (12.0 * std::log2 (hz / t.snapRefHz));
                    ratio = t.snapRefHz * std::pow (2.0, (note + settings.shift) / 12.0) / hz;
                }
                else
                    ratio = t.fixedHz * std::pow (2.0, settings.shift / 12.0) / hz;
            }
            const double squeeze = std::pow (2.0, settings.throat / 12.0) * (settings.follow ? ratio : 1.0);
            const double period = m.voiced ? m.period : plain;
            const double spacing = period / ratio;

            {
                // window: flat top of (1 - taper) periods, cosine sides of `taper` periods each
                const double flat = 0.5 * (1.0 - t.taper) * period, side = t.taper * period;
                const double half = flat + side;
                const double halfOut = std::min (half / squeeze, (double) schedule);
                const double cut = std::min (1.0, 1.0 / squeeze);
                const auto& ker = kernel();
                const int reach = (int) std::ceil (Kernel::halfWidth / cut);
                const long long first = (long long) std::ceil (s - halfOut), last = (long long) std::floor (s + halfOut);
                for (long long k = first; k <= last; ++k)
                {
                    const double u = ((double) k - s) * squeeze;     // input samples from the centre
                    const double a = std::abs (u);
                    if (a >= half) continue;
                    const double w = a <= flat ? 1.0 : 0.5 * (1.0 + std::cos (pi * (a - flat) / side));
                    const double pos = m.at + u;
                    const long long base = (long long) std::floor (pos);
                    const double frac = pos - (double) base;
                    double v = 0.0;
                    if (frac == 0.0 && cut >= 1.0)
                        v = input (ch, base);
                    else
                        for (int j = -reach + 1; j <= reach; ++j)
                            v += input (ch, base + j) * cut * ker.at (((double) j - frac) * cut);
                    ch.acc[(size_t) (k & (size - 1))] += w * v;
                }
            }
            ch.nextGrain = s + spacing;
        }
    };
}
