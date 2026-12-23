#pragma once

#include "FlankDsp.h"

// Signal path of the built-in "Split Flank" (stereo doubler above a split
// frequency) without engine or JUCE dependencies (the plugin in
// SplitFlank.cpp wraps it; an offline harness can run it on raw samples).
//
//   left, right -> split at Floor -> low band ---------------------------> out
//                               \-> high band -> sides ------------------> out
//                                            \-> middle -> dry part -----> out
//                                                      \-> input -> clipper
//                                 -> tone -> delay line -> two copies ---> out
//
// Below Floor the signal stays as it is. Above it only the middle (what
// left and right have in common) is doubled; what differs between the sides
// passes dry. The clipper, the delay line and the jumps of the copies are
// the ones of FlankDsp.h.
namespace dawd::splitflank
{
    using flank::Voice;

    // Settings of the knobs
    struct Settings
    {
        Voice voice = Voice::rough;
        double spread = 1.0;       // 1 = the detune of the voice, 0 = none, 2 = double
        double reach = 1.0;        // 1 = the delays of the voice, 0.5 = half, 2 = double
        double floorHz = 20.0;     // only what is above it is doubled
        double inputDb = 0.0;
        double width = 1.0;        // 0 = both copies in the middle, 1 = hard left and right
        double outputDb = 0.0;     // of the copies
        double blend = 1.0;        // 0 dry .. 1 copies
    };

    // The delays of a voice at reach 1. A part of them grows with reach, the
    // rest is fixed. The copy that gets slower starts at the short end of its
    // range, the other one at the long end; the range is as long as the
    // longest jump.
    struct Delays
    {
        double leftMs, rightMs, mostMs, fixedMs;
    };

    // Every measured or fitted number in one place
    struct Tuning
    {
        // cents, then the places of the delays (filled in by numbersAt), fade, treble, straight read, limits
        std::array<flank::VoiceNumbers, 3> voices { {
            {  9.0, 0.0, 0.0, 0.0, 0.0, 20.0, true,  true,  0.8393, 0.7924, 0.0364, true },
            {  9.0, 0.0, 0.0, 0.0, 0.0, 20.0, true,  false, 0.8393, 0.7924, 0.0364, true },
            { -9.0, 0.0, 0.0, 0.0, 0.0,  6.0, false, false, 0.8287, 0.8383, 0.0364, true } } };

        // the short end of the left and of the right range
        std::array<Delays, 3> delays { { { 17.0, 20.1, 20.0, 0.30 }, { 2.0, 25.1, 13.5, 0.61 }, { 5.0, 7.0, 40.0, 0.65 } } };
        double longestJumpMs = 50.0, shortestJump = 0.5;      // the second one in longest jumps

        double trebleLowHz = 2392.0, trebleHighHz = 9385.0;   // zero and pole of the treble shelf
        // The tone filter is fixed in samples: at another sample rate it
        // moves along, so a higher rate is flatter in what one can hear.
        double toneRate = 44100.0, toneDb = -2.4006;
        std::array<flank::Bell, 3> bells { { { 7247.9, 2.4097, 0.4843 }, { 9547.8, -4.0255, 0.6986 }, { 14272.3, 3.8943, 0.5482 } } };
        std::array<flank::Corner, 2> corners { { { 19571.8, 0.3569 }, { 20890.9, 4.4624 } } };
        flank::Reading reading { 16, 7.0093, 0.8616 };
        double upCorner = 0.59, downCorner = 0.5;             // of the two filters around the clipper
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    inline flank::VoiceNumbers numbersAt (Voice voice, double reach)
    {
        const auto& t = tuning();
        auto v = t.voices[(size_t) voice];
        const auto& d = t.delays[(size_t) voice];
        v.mostMs = std::min (d.mostMs * reach, t.longestJumpMs);
        v.leastMs = v.mostMs * t.shortestJump;
        v.leftMs = d.leftMs * reach + d.fixedMs + (v.cents > 0.0 ? 0.0 : v.mostMs);
        v.rightMs = d.rightMs * reach + d.fixedMs + (v.cents > 0.0 ? v.mostMs : 0.0);
        return v;
    }

    // Splits a channel into two bands that add up flat (Linkwitz-Riley, 24 dB
    // per octave; the sum turns the phase around the split). State-variable
    // filters, so the frequency can move while it plays.
    class Split
    {
    public:
        void reset() { first = low = high = {}; }

        // g = tan (pi * Hz / rate); returns the high band, `lows` gets the low one
        double process (double x, double g, double& lows)
        {
            double h, other;
            first.process (x, g, lows, h);
            low.process (lows, g, lows, other);
            high.process (h, g, other, h);
            return h;
        }

    private:
        // Two poles, Butterworth
        struct Stage
        {
            double s1 = 0.0, s2 = 0.0;

            void process (double x, double g, double& lowOut, double& highOut)
            {
                constexpr double damping = 1.41421356237309505;
                const double h = (x - (damping + g) * s1 - s2) / (1.0 + g * (damping + g));
                const double b = g * h + s1, l = g * b + s2;
                s1 = g * h + b;
                s2 = g * b + l;
                lowOut = l;
                highOut = h;
            }
        };

        Stage first, low, high;
    };

    class Processor
    {
    public:
        // The copies are late on purpose, the dry signal is not: no latency to report
        void prepare (double sampleRate)
        {
            rate = sampleRate;
            const auto& t = tuning();
            drive.prepare (rate, t.trebleLowHz, t.trebleHighHz, t.upCorner, t.downCorner);

            for (size_t i = 0; i < t.bells.size(); ++i)
                tone[i].setBell (t.bells[i], t.toneRate);

            for (size_t i = 0; i < t.corners.size(); ++i)
                tone[t.bells.size() + i].setLowPass (t.corners[i], t.toneRate);

            numbers = numbersAt (settings.voice, settings.reach);
            copies.prepare (rate, t.reading, numbers);
            reset();
        }

        void reset()
        {
            copies.reset (numbers);
            drive.reset();

            for (auto& b : tone)
                b.s1 = b.s2 = 0.0;

            for (auto& s : splits)
                s.reset();

            g = splitAt (settings.floorHz);
        }

        void setSettings (const Settings& s)
        {
            const bool other = s.voice != settings.voice, moved = s.reach != settings.reach;
            settings = s;
            settings.reach = std::clamp (s.reach, 0.5, 2.0);

            if (! copies.ready() || ! (other || moved))
                return;

            numbers = numbersAt (settings.voice, settings.reach);

            if (other)
                copies.change (numbers);
            else
                copies.move (numbers);
        }

        void process (float* const* data, int numChannels, int numSamples)
        {
            if (numChannels < 1 || numSamples < 1 || ! copies.ready())
                return;

            const double ratio = std::exp2 (numbers.cents * std::clamp (settings.spread, 0.0, 2.0) / 1200.0);
            const std::array<double, 2> slope { 1.0 - ratio, 1.0 - 1.0 / ratio };
            const double in = flank::dbToGain (settings.inputDb), toneGain = flank::dbToGain (tuning().toneDb);
            const double mix = std::clamp (settings.blend, 0.0, 1.0) * flank::pi / 2.0, dry = std::cos (mix);
            const double wet = std::sin (mix) * flank::dbToGain (settings.outputDb);
            const double side = std::clamp (settings.width, 0.0, 1.0);
            const double own = wet * (0.5 + 0.5 * side), other = wet * (0.5 - 0.5 * side);
            auto curve = numbers;
            curve.clipKnee *= std::pow (std::min (in, 2.0), 2.0);   // the bend gets wider with Input, up to 6 dB
            const double step = (splitAt (settings.floorHz) - g) / numSamples;
            float* left = data[0];
            float* right = numChannels > 1 ? data[1] : nullptr;

            for (int i = 0; i < numSamples; ++i)
            {
                g += step;
                double lowLeft = 0.0, lowRight = 0.0;
                const double highLeft = splits[0].process (left[i], g, lowLeft);
                const double highRight = right != nullptr ? splits[1].process (right[i], g, lowRight) : highLeft;
                const double middle = 0.5 * (highLeft + highRight);
                double x = drive.process (curve, middle * in);

                for (auto& b : tone)
                    x = b.process (x);

                copies.push (x * toneGain);
                const double a = copies.next (0, numbers, slope[0]), b = copies.next (1, numbers, slope[1]);

                if (right != nullptr)
                {
                    left[i] = (float) (lowLeft + highLeft + (dry - 1.0) * middle + own * a + other * b);
                    right[i] = (float) (lowRight + highRight + (dry - 1.0) * middle + own * b + other * a);
                }
                else
                {
                    left[i] = (float) (lowLeft + dry * middle + 0.5 * wet * (a + b));
                }
            }
        }

    private:
        double splitAt (double hz) const { return std::tan (flank::pi * std::clamp (hz, 10.0, 0.45 * rate) / rate); }

        double rate = 44100.0, g = 0.0;
        Settings settings;
        flank::VoiceNumbers numbers = numbersAt (Voice::rough, 1.0);
        std::array<Split, 2> splits {};
        flank::Drive drive;
        std::array<flank::Biquad, 5> tone {};
        flank::Copies copies;
    };
}
