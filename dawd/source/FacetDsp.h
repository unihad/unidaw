#pragma once

// "Facet", a pair of digital oscillators for the modular synth, without engine
// or JUCE code. One voice, one channel; run it at the doubled sample rate.
//
// Seven shapes, each with two knobs from 0 to 1, Form and Twist:
//   Swarm     seven ramps. Form spreads them, Twist brings the six outer ones up
//   Wrap      a triangle too tall for its range, what sticks out comes in again
//             on the other side. Form lowers it, Twist leans it over
//   Noise     noise around the note. Form raises its colour, Twist narrows it to
//             a whistle
//   Echo      a ramp that hears itself three quarters of a period later. Twist:
//             how much; from the middle on the shape keeps moving
//   Pulse     Form is the width, Twist adds a burst of teeth around its middle
//   Ramp      Form bends it both ways, 0.5 is straight
//   Triangle  Form folds it inwards, Twist leans it over
// Between the two: oscillator 1 moves the pitch of 2 (in octaves), restarts it
// (sync), or multiplies it (ring); Mix goes from 1 to 2.
//
// The shapes are formulas over the phase. With `clean` every jump and every
// corner is replaced by its band-limited version (a short table, so the sound
// comes `latency` samples later). Without it the formula is sampled as it is
// and high notes get the rough edge of early digital synths.
//
// Height: a plain ramp or pulse reaches 1, a triangle 2, bursts up to 3. Uneven
// shapes carry a constant part, which the filter behind has to take away.
// The numbers of the sound sit in Tuning.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace dawd::facet
{
    constexpr double pi = 3.14159265358979323846;

    enum class Shape { swarm, wrap, noise, echo, pulse, ramp, triangle };

    struct Tuning
    {
        static constexpr double bend = 5.0;              // third-order part of Ramp and Triangle
        static constexpr double triangle = 2.0;          // height
        static constexpr double wrapHigh = 2.0, wrapLess = 0.5;
        static constexpr double burstTeeth = 16.0;       // teeth per period at full Twist
        static constexpr double burstLength = 4.0;       // teeth on each side of the middle
        static constexpr double burstHeight = 4.0;

        // Swarm: places of the outer ramps, how the spread grows (every 0.05 of
        // Form), levels, and the high pass that follows the note
        static constexpr std::array<double, 6> swarmPlaces { -0.10994, -0.06285, -0.01945, 0.01993, 0.06221, 0.10746 };
        static constexpr std::array<double, 21> swarmSpread { 0.0, 0.0091, 0.0182, 0.03123, 0.04438, 0.05632, 0.06664,
            0.07501, 0.08181, 0.08834, 0.09598, 0.10708, 0.12431, 0.15093, 0.19088, 0.24863, 0.32931, 0.43828, 0.58181, 0.76659, 1.0 };
        static constexpr double swarmCentre = 0.7192, swarmCentreLess = 0.3995;
        static constexpr std::array<double, 4> swarmSides { 0.0301, 1.2, -1.2, 0.4 };
        static constexpr double swarmCut = 1.2502, swarmDamping = 0.5992;

        static constexpr double noiseHeight = 2.775;     // white, at 88.2 kHz
        static constexpr double noiseCut = 2.0;          // times the note, two octaves up with Form
        static constexpr std::array<double, 4> noiseDamping { 0.0791, 0.7106, 0.7697, -0.1544 };   // root of it, over 1 - Twist

        static constexpr double echoDrive = 1.5, echoLimit = 1.5, echoCutHz = 51.2;
        static constexpr double echoAmount = 6.0;        // times the square of Twist
        static constexpr double echoTime = 0.75;         // periods
    };

    struct Settings
    {
        struct Osc
        {
            Shape shape = Shape::ramp;
            double form = 0.5, twist = 0.0;   // 0 ... 1
            double pitch = 0.0;               // semitones
        };

        std::array<Osc, 2> osc {};
        double mix = 0.0;                     // 0 = oscillator 1, 1 = oscillator 2
        double fm = 0.0;                      // octaves oscillator 2 moves per 1 of oscillator 1
        bool sync = false, ring = false, clean = true;
    };

    // Repeatable random numbers: every render sounds the same
    struct Random
    {
        uint32_t s = 0x46616365;
        double next()   // -1 ... 1
        {
            s ^= s << 13;
            s ^= s >> 17;
            s ^= s << 5;
            return (double) s / 2147483648.0 - 1.0;
        }
    };

    // What a jump and a corner lack to be band-limited: flat to about 20 kHz,
    // 70 dB down from about 70 kHz (at 88.2 kHz)
    class Smoothing
    {
    public:
        static constexpr int half = 4, points = 2 * half, fine = 128;

        static const Smoothing& get()
        {
            static const Smoothing s;
            return s;
        }

        // since: samples since the event at the first of the `points` samples + half, 0 ... 1
        void add (std::array<double, points>& to, int first, double since, double jump, double corner) const
        {
            const double x = since * fine;
            const int i = std::min ((int) x, fine - 1);
            const double u = x - i;

            for (int k = 0; k < points; ++k)
            {
                const auto& a = table[(size_t) (k * fine + i)];
                const auto& b = table[(size_t) (k * fine + i + 1)];
                // the step itself sits between two samples, never inside the table
                to[(size_t) ((first + k) % points)] += jump * (a[0] + u * (b[0] - a[0]) - (k >= half ? 1.0 : 0.0))
                                                     + corner * (a[1] + u * (b[1] - a[1]) - (k >= half ? k - half + since : 0.0));
            }
        }

    private:
        Smoothing()
        {
            const auto bessel = [] (double x) {
                double sum = 1.0, term = 1.0;
                for (int k = 1; k < 30; ++k) { term *= x * x / (4.0 * k * k); sum += term; }
                return sum;
            };
            const auto pulse = [&] (double x) {
                const double w = 1.0 - x * x / (half * half);
                return w <= 0.0 ? 0.0 : bessel (6.76 * std::sqrt (w)) * (std::abs (x) < 1.0e-9 ? 1.0 : std::sin (pi * x) / (pi * x));
            };

            // running sums, 8 steps between two entries
            constexpr int inner = 8;
            const double dt = 1.0 / (fine * inner);
            double area = 0.0, ramp = 0.0;

            for (size_t i = 0; i < table.size(); ++i)
            {
                table[i] = { area, ramp };

                for (int k = 0; k < inner; ++k)
                {
                    const double x = -half + ((double) i * inner + k + 0.5) * dt, more = pulse (x) * dt;
                    ramp += (area + 0.5 * more) * dt;
                    area += more;
                }
            }

            const double all = table.back()[0];

            for (auto& t : table)
                t = { t[0] / all, t[1] / all };
        }

        std::array<std::array<double, 2>, points * fine + 1> table {};   // step, ramp
    };

    // Second-order low or high pass, solved without a delay in its loop
    class Pass
    {
    public:
        void reset() { a = b = 0.0; }

        void set (double hz, double damping, double rate)
        {
            g = std::tan (pi * std::min (hz / rate, 0.45));
            k = damping;
            h = 1.0 / (1.0 + g * (g + k));
        }

        double high (double x)
        {
            const double y = (x - (g + k) * a - b) * h, band = g * y + a, low = g * band + b;
            a = g * y + band;
            b = g * band + low;
            return y;
        }

        double low (double x)
        {
            const double y = (x - (g + k) * a - b) * h, band = g * y + a, l = g * band + b;
            a = g * y + band;
            b = g * band + l;
            return l;
        }

    private:
        double g = 0.0, k = 1.0, h = 1.0, a = 0.0, b = 0.0;
    };

    class OnePoleCut
    {
    public:
        void set (double hz, double rate) { c = std::exp (-2.0 * pi * hz / rate); }
        void reset() { x1 = y1 = 0.0; }
        double process (double x) { y1 = c * (y1 + x - x1); x1 = x; return y1; }

    private:
        double c = 1.0, x1 = 0.0, y1 = 0.0;
    };

    //==========================================================================
    class Oscillator
    {
    public:
        static constexpr int latency = Smoothing::half;

        void prepare (double newRate, uint32_t seed)
        {
            rate = newRate;
            random.s = seed != 0 ? seed : 1;
            cut[0].set (Tuning::echoCutHz, rate);
            cut[1].set (Tuning::echoCutHz, rate);
            echo.assign ((size_t) echoSize, 0.0f);
            reset();
        }

        // Silent, at a new place in the period
        void reset()
        {
            phase = 0.5 + 0.5 * random.next();

            for (auto& s : sides)
                s = 0.5 + 0.5 * random.next();

            naive.fill (0.0);
            repair.fill (0.0);
            std::fill (echo.begin(), echo.end(), 0.0f);

            for (auto& p : pass) p.reset();
            for (auto& c : cut) c.reset();

            place();
        }

        void setPhase (double p) { phase = p - std::floor (p); place(); }

        // Once per block; step: periods per sample
        void control (const Settings::Osc& o, bool isClean, double newStep)
        {
            step = std::clamp (newStep, 1.0e-7, 0.45);
            clean = isClean;
            const double form = std::clamp (o.form, 0.0, 1.0), twist = std::clamp (o.twist, 0.0, 1.0);

            if (o.shape != shape || form != a || twist != b)
            {
                if (o.shape != shape)
                {
                    // nothing of the last shape rings on in the filters of this one
                    for (auto& p : pass) p.reset();
                    for (auto& c : cut) c.reset();
                    std::fill (echo.begin(), echo.end(), 0.0f);
                }

                shape = o.shape;
                a = form;
                b = twist;
                arrange();
            }

            switch (shape)
            {
                case Shape::swarm:
                    pass[0].set (Tuning::swarmCut * step * rate, Tuning::swarmDamping, rate);
                    break;

                case Shape::noise:
                    for (auto& p : pass)
                        p.set (Tuning::noiseCut * std::exp2 (2.0 * a) * step * rate, damping, rate);
                    break;

                case Shape::echo:
                    echoSteps = std::clamp ((int) std::lround (Tuning::echoTime / step) + 1, 1, echoSize - 1);
                    break;

                default:
                    break;
            }
        }

        double currentStep() const { return step; }

        // Next sample. restart: samples since oscillator 1 began its period, or
        // below 0. The value as it is now stays in raw(), the return value is
        // `latency` samples older.
        double next (double thisStep, double restart = -1.0)
        {
            now = (now + 1) % Smoothing::points;
            repair[(size_t) ((now + Smoothing::half - 1) % Smoothing::points)] = 0.0;   // the newest one an event may reach
            wrapped = -1.0;

            if (shape == Shape::noise)
                advanceNoise();
            else
            {
                if (restart >= 0.0)
                {
                    move (thisStep * (1.0 - restart), thisStep, restart);
                    const auto before = edge (phase, false);
                    phase = thisStep;   // a restart begins one sample in
                    upcoming = 0;
                    const auto after = edge (phase, true);
                    event (restart, after[0] - before[0], (after[1] - before[1]) * thisStep);
                    while (upcoming < count && corners[(size_t) upcoming].at <= phase) ++upcoming;
                    move (thisStep * restart, thisStep, 0.0);
                }
                else
                    move (thisStep, thisStep, 0.0);

                value = shape == Shape::swarm ? centre * plain (phase) + swarm (thisStep) : plain (phase);
            }

            naive[(size_t) now] = value;
            const auto old = (size_t) ((now + Smoothing::points - latency) % Smoothing::points);
            const double y = naive[old] + repair[old];

            switch (shape)
            {
                case Shape::swarm:  return pass[0].high (y);
                case Shape::echo:   return withEcho (y);
                default:            return y;
            }
        }

        double raw() const { return value; }
        double wrap() const { return wrapped; }   // samples since the period began in the last next(), or below 0

    private:
        struct Corner { double at = 0.0, jump = 0.0, slope = 0.0; };

        static constexpr int echoSize = 1 << 14;

        // The shapes, over a phase of 0 ... 1
        double plain (double p) const
        {
            switch (shape)
            {
                case Shape::wrap:
                {
                    const double y = -height * leaning (p);
                    return y - 2.0 * std::floor (0.5 * (y + 1.0));
                }

                case Shape::pulse:
                {
                    const double level = p < 1.0 - a ? -1.0 : 1.0, teeth = Tuning::burstTeeth * b * std::abs (p - 0.5);
                    return teeth < Tuning::burstLength ? level * (1.0 - Tuning::burstHeight * (teeth - std::floor (teeth))) : level;
                }

                case Shape::ramp:
                {
                    const double s = 2.0 * p - 1.0;
                    return s + (2.0 * a - 1.0) * Tuning::bend * s * (s * s - 1.0);
                }

                case Shape::triangle:
                {
                    const double t = leaning (p);
                    return Tuning::triangle * (t + a * Tuning::bend * t * (t * t - 1.0));
                }

                default:
                    return 2.0 * p - 1.0;
            }
        }

        // Triangle that starts at the top; Twist lets it rise sooner and rounds it out
        double leaning (double p) const
        {
            p += top;
            p -= std::floor (p);
            const double t = 4.0 * lean (p);
            return t < 2.0 ? t - 1.0 : 3.0 - t;
        }

        double lean (double p) const
        {
            const double r = 1.0 - p;
            return p + b * (r - r * r * r);
        }

        double unlean (double y) const   // the curve only flattens, so Newton comes from below
        {
            double p = 0.0;

            for (int i = 0; i < 12; ++i)
            {
                const double r = 1.0 - p, move = (y - lean (p)) / (1.0 - b + 3.0 * b * r * r);
                p += move;

                if (move < 1.0e-12)
                    break;
            }

            return p;
        }

        // Value and slope just before or behind a place
        std::array<double, 2> edge (double p, bool behind) const
        {
            constexpr double tiny = 1.0e-9;
            const double way = behind ? 1.0 : -1.0;
            double h = 1.0e-5;   // shorter if the next corner is closer

            for (int i = 0; i < count; ++i)
            {
                double gap = way * (corners[(size_t) i].at - p);
                gap -= std::floor (gap);

                if (gap > 2.0 * tiny && gap < 2.0 * h)
                    h = 0.5 * gap;
            }

            const auto at = [&] (double q) { return level() * plain (q - std::floor (q)); };
            const double y = at (p + way * tiny);
            return { y, way * (at (p + way * (tiny + h)) - y) / h };
        }

        double level() const { return shape == Shape::swarm ? centre : 1.0; }

        // New knobs: numbers of the shape, and where it jumps or has a corner
        void arrange()
        {
            count = 0;
            top = 0.0;
            const auto mark = [this] (double at) {
                if (at >= 0.0 && at < 1.0 && count < (int) corners.size())
                    corners[(size_t) count++].at = at;
            };
            mark (0.0);

            switch (shape)
            {
                case Shape::swarm:
                {
                    const double x = a * (double) (Tuning::swarmSpread.size() - 1);
                    const auto i = std::min ((size_t) x, Tuning::swarmSpread.size() - 2);
                    spread = Tuning::swarmSpread[i] + (x - (double) i) * (Tuning::swarmSpread[i + 1] - Tuning::swarmSpread[i]);
                    centre = Tuning::swarmCentre - Tuning::swarmCentreLess * b;
                    const auto& s = Tuning::swarmSides;
                    side = s[0] + b * (s[1] + b * (s[2] + b * s[3]));
                    break;
                }

                case Shape::noise:
                {
                    const auto& d = Tuning::noiseDamping;
                    const double x = 1.0 - b, root = d[0] + x * (d[1] + x * (d[2] + x * d[3]));
                    damping = root * root;
                    break;
                }

                case Shape::wrap:
                case Shape::triangle:
                {
                    top = 0.5;
                    mark (1.0 - top);

                    // the peak comes before 0 with Twist; without it 0 is the peak
                    if (const double peak = unlean (0.5) - top + 1.0; peak < 1.0 - 2.0e-5)
                        mark (peak);

                    if (shape == Shape::wrap)
                    {
                        height = Tuning::wrapHigh - Tuning::wrapLess * a;

                        for (const double t : { -1.0 / height, 1.0 / height })
                            for (const double y : { 0.25 * (t + 1.0), 0.25 * (3.0 - t) })
                            {
                                const double p = unlean (y) - top;
                                mark (p < 0.0 ? p + 1.0 : p);
                            }
                    }

                    break;
                }

                case Shape::pulse:
                    if (a > 0.0)
                        mark (1.0 - a);

                    if (b > 0.0)
                    {
                        mark (0.5);

                        for (int i = 1; i <= (int) Tuning::burstLength; ++i)
                        {
                            const double away = i / (Tuning::burstTeeth * b);

                            if (away < 0.5)
                            {
                                mark (0.5 - away);
                                mark (0.5 + away);
                            }
                        }
                    }

                    break;

                default:
                    break;
            }

            const auto end = corners.begin() + count;
            std::sort (corners.begin(), end, [] (const Corner& x, const Corner& y) { return x.at < y.at; });
            // two in one place count once
            count = (int) (std::unique (corners.begin(), end, [] (const Corner& x, const Corner& y) { return y.at - x.at < 1.0e-7; }) - corners.begin());

            for (int i = 0; i < count; ++i)
            {
                auto& c = corners[(size_t) i];
                const auto before = edge (c.at, false), behind = edge (c.at, true);
                c.jump = behind[0] - before[0];
                c.slope = behind[1] - before[1];
            }

            place();
        }

        void place()
        {
            upcoming = 0;

            while (upcoming < count && corners[(size_t) upcoming].at <= phase)
                ++upcoming;
        }

        void event (double since, double jump, double corner)
        {
            if (clean)
                Smoothing::get().add (repair, now + Smoothing::points - Smoothing::half, std::clamp (since, 0.0, 1.0), jump, corner);
        }

        // Moves the phase and smooths what it passes. later: samples from the
        // end of this move to the sample itself
        void move (double way, double thisStep, double later)
        {
            double end = phase + way;

            for (;;)
            {
                if (upcoming >= count)
                {
                    if (end < 1.0)
                        break;

                    end -= 1.0;
                    upcoming = 0;
                }

                const auto& c = corners[(size_t) upcoming];

                if (c.at > end)
                    break;

                const double since = later + (end - c.at) / thisStep;

                if (upcoming == 0)
                    wrapped = since;

                event (since, c.jump, c.slope * thisStep);
                ++upcoming;
            }

            phase = end;
        }

        double swarm (double thisStep)
        {
            double sum = 0.0;

            for (size_t i = 0; i < sides.size(); ++i)
            {
                const double s = thisStep * (1.0 + spread * Tuning::swarmPlaces[i]);
                sides[i] += s;

                if (sides[i] >= 1.0)
                {
                    sides[i] -= 1.0;
                    event (sides[i] / s, -2.0 * side, 0.0);
                }

                sum += 2.0 * sides[i] - 1.0;
            }

            return side * sum;
        }

        void advanceNoise()
        {
            const double x = Tuning::noiseHeight * std::sqrt (rate / 88200.0) * damping * random.next();
            value = pass[1].low (pass[0].low (x));
        }

        double withEcho (double x)
        {
            const double back = cut[0].process (Tuning::echoAmount * b * b * echo[(size_t) ((echoAt - echoSteps) & (echoSize - 1))]);
            const double y = cut[1].process (Tuning::echoDrive * x + std::clamp (back, -Tuning::echoLimit, Tuning::echoLimit));
            value = std::clamp (y, -Tuning::echoLimit, Tuning::echoLimit);
            echo[(size_t) echoAt] = (float) value;
            echoAt = (echoAt + 1) & (echoSize - 1);
            return value;
        }

        double rate = 88200.0, step = 0.005, phase = 0.0, value = 0.0, wrapped = -1.0;
        Shape shape = Shape::ramp;
        double a = -1.0, b = -1.0;   // Form, Twist
        bool clean = true;
        Random random;

        std::array<Corner, 12> corners {};
        int count = 0, upcoming = 0, now = 0;
        std::array<double, Smoothing::points> naive {}, repair {};

        double top = 0.0, height = 2.0;                          // Wrap, Triangle
        std::array<double, 6> sides {};                          // Swarm
        double spread = 0.0, centre = 1.0, side = 0.0;
        double damping = 1.0;                                    // Noise
        std::array<Pass, 2> pass;
        std::array<OnePoleCut, 2> cut;                           // Echo
        std::vector<float> echo;
        int echoAt = 0, echoSteps = 1;
    };

    //==========================================================================
    class Pair
    {
    public:
        static constexpr int latency = Oscillator::latency;

        // oversampledRate: twice the sample rate
        void prepare (double oversampledRate, uint32_t seed)
        {
            rate = oversampledRate;
            Random seeds;
            seeds.s = seed != 0 ? seed : 1;

            for (auto& o : osc)
            {
                seeds.next();
                o.prepare (rate, seeds.s);
            }

            fresh = true;
        }

        void reset()
        {
            for (auto& o : osc)
                o.reset();

            fresh = true;
        }

        // Once per block of `steps` calls of next(). hz: the note, with bend and glide
        void control (const Settings& s, double hz, int steps)
        {
            for (size_t i = 0; i < osc.size(); ++i)
                osc[i].control (s.osc[i], s.clean, hz * std::exp2 (s.osc[i].pitch / 12.0) / rate);

            sync = s.sync;
            ring = s.ring;
            const double m = std::clamp (s.mix, 0.0, 1.0);
            const std::array<double, 3> goal { share (1.0 - m), share (m), s.fm };

            for (size_t i = 0; i < goal.size(); ++i)
            {
                if (fresh)
                    now[i] = goal[i];

                slide[i] = (goal[i] - now[i]) / steps;
            }

            needSecond = goal[1] > 0.0 || now[1] > 0.0;
            fresh = false;
        }

        double next()
        {
            for (size_t i = 0; i < now.size(); ++i)
                now[i] += slide[i];

            const double first = osc[0].next (osc[0].currentStep());

            if (! needSecond)
                return now[0] * first;

            double step = osc[1].currentStep();

            if (now[2] != 0.0)
                step = std::min (0.45, step * std::exp2 (now[2] * osc[0].raw()));

            const double second = osc[1].next (step, sync ? osc[0].wrap() : -1.0);
            return now[0] * first + now[1] * (ring ? first * second : second);
        }

    private:
        // equal power within 0.1 dB, 0.7071 in the middle
        static double share (double x) { return x * (1.8284271 - 0.8284271 * x); }

        std::array<Oscillator, 2> osc;
        double rate = 88200.0;
        std::array<double, 3> now {}, slide {};   // levels of 1 and 2, FM
        bool sync = false, ring = false, needSecond = true, fresh = true;
    };
}
