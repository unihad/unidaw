#pragma once

// Signal path of the built-in "Hearth" (warm preamp) without engine or
// JUCE dependencies (the plugin in Hearth.cpp wraps it; an offline harness
// can run it on raw samples).
//
//   in -> (Mic: low dip, top cut) -> drive gain -> coupling high pass
//      -> low bump -> top lift -> 4x up
//      -> first stage (mild, soft knee per side) -> low shelf (Low)
//      -> high shelf (High) -> output gain -> second stage (hard,
//      asymmetric, its bias follows the level) -> 4x down -> DC block
//      -> low pass -> blend with dry -> + hiss
//
// Drive and Output are both gains into a stage: Drive into the first one,
// Output into the second one, so turning Output up also adds distortion.
// The second stage bends much earlier on one side, so high drive brings a
// strong second harmonic. The tone stack sits between the stages: more
// Low drives the second stage harder. A Low boost leaves the DC that the
// first stage makes at high drive alone; boosted, it would push the second
// stage off its working point and high tones would lose up to 15 dB.
// Boost and cut of a shelf have their own frequency and Q; the frequency
// moves with the knob. Mic is the other
// input: a wide dip in the lows and less top, the same gain in the mids.
// Hiss is a quiet noise floor.
//
// Every number lives in Tuning. The filters were fitted to the measured
// small-signal responses, then the stages, the follower, the hiss and the
// blend in one joint search over all settings; the Low boost and dcHz
// again later on the Low settings. The wet path has the latency of the
// oversampler; the dry path is delayed by the same amount.

#include "SaturatorDsp.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include <algorithm>

namespace dawd::hearth
{
    using saturator::Biquad;
    using saturator::BiquadState;
    using saturator::Oversampler;

    struct Settings
    {
        double driveDb = 0.0;    // -15..15
        double lowDb = 0.0;      // -10..10
        double highDb = 0.0;     // -10..10
        double outputDb = 0.0;   // -15..15
        double blend = 100.0;    // 0..100 %
        bool mic = false;        // input: line (false) or mic (true)
        bool hiss = false;
    };

    // One stage: gain into the curve, bias, knee and sharpness per side,
    // linear leak. Its small-signal gain is about 1 (divided by the gain).
    struct Stage
    {
        double scale, bias, kneePos, sharpPos, kneeNeg, sharpNeg, leak;
    };

    struct Tuning
    {
        Stage first  { 0.104071, 0.00867062, 1.48978, 0.917708, 1.44172, 2.82897, 0.01228 };
        Stage second { 1.63553, 0.461177, 1.00629, 6.46086, 0.778675, 10.6364, 0.0095346 };
        // gain (dB) after the second stage
        double outDb = 0.284402;
        // level follower: moves the bias of the second stage with the level
        double followBias = -1.06626, attackMs = 1.58114, releaseMs = 8.96628;
        // Mic input: bell in the lows and one at the top (Hz, Q, dB)
        double micHz = 157.7393, micQ = 0.6994, micDb = -4.0731;
        double micTopHz = 14874.0158, micTopQ = 3.9084, micTopDb = -15.0;
        // low bump and top lift of both inputs (bells: Hz, Q, dB)
        double bumpHz = 28.7823, bumpQ = 1.002, bumpDb = 1.2064;
        double airHz = 14769.8363, airQ = 3.9455, airDb = 7.5923;
        // coupling high pass before the first stage, low pass at the end
        double hpHz = 1.0, hpQ = 0.3094, lpHz = 21800.0, lpQ = 0.418;
        // a low boost leaves the DC of the first stage alone: the shelf works
        // on the signal minus its low pass at dcHz (0 = on the whole signal)
        double dcHz = 14.1146;
        // tone: shelf frequency (at the end of the knob), Q and dB of the
        // shelf per dB of the knob, for boost and cut; the knob turns as
        // 10 * (|k| / 10)^pow, the frequency moves as (|k| / 10)^fPow
        double lowHz = 267.089, lowQ = 0.484562, lowPerDb = 1.02626;
        double lowCutHz = 259.9757, lowCutQ = 0.5019, lowCutPerDb = 1.0184;
        double highHz = 9585.7167, highQ = 0.2, highPerDb = 1.4978;
        double highCutHz = 7531.8854, highCutQ = 0.5481, highCutPerDb = 1.2601;
        double lowPow = 0.622328, highPow = 1.349, lowFPow = 1.0, highFPow = 1.0;
        // hiss: level (dBFS RMS) and low pass of the noise
        double hissDb = -80.5397, hissHz = 5740.3;
        // blend: wet share = (blend / 100)^blendPow
        double blendPow = 0.999308;
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }

    // Soft knee: u / (1 + (|u| / knee)^sharp)^(1 / sharp), per side
    inline double bend (double u, double knee, double sharp)
    {
        const double a = std::abs (u) / std::max (1e-6, knee);
        return u / std::pow (1.0 + std::pow (a, sharp), 1.0 / sharp);
    }

    inline double curve (const Stage& s, double u)
    {
        const double y = u >= 0.0 ? bend (u, s.kneePos, s.sharpPos) : bend (u, s.kneeNeg, s.sharpNeg);
        return y + s.leak * u;
    }

    // Stage output for input u with the bias b: zero at rest
    inline double stage (const Stage& s, double u, double b)
    {
        return (curve (s, s.scale * u + b) - curve (s, b)) / s.scale;
    }

    class Processor
    {
    public:
        void prepare (double sampleRate, int numChannels)
        {
            rate = sampleRate;
            channels.assign ((size_t) std::max (0, numChannels), {});
            setSettings (settings);
        }

        void reset()
        {
            for (auto& c : channels)
                c = {};
        }

        static int latencySamples()            { return Oversampler::latency; }

        void setSettings (const Settings& s)
        {
            settings = s;
            const auto& t = tuning();
            const double osRate = rate * Oversampler::os;
            mic = Biquad::make (Biquad::Kind::peak, rate, t.micHz, t.micQ, t.micDb);
            micTop = Biquad::make (Biquad::Kind::peak, rate, t.micTopHz, t.micTopQ, t.micTopDb);
            bump = Biquad::make (Biquad::Kind::peak, rate, t.bumpHz, t.bumpQ, t.bumpDb);
            air = Biquad::make (Biquad::Kind::peak, rate, std::min (t.airHz, rate * 0.45), t.airQ, t.airDb);
            hp = Biquad::make (Biquad::Kind::highPass, rate, t.hpHz, t.hpQ);
            const double lk = std::clamp (s.lowDb, -10.0, 10.0), hk = std::clamp (s.highDb, -10.0, 10.0);
            const double lf = std::pow (std::max (std::abs (lk), 0.01) / 10.0, t.lowFPow);
            const double hf = std::pow (std::max (std::abs (hk), 0.01) / 10.0, t.highFPow);
            const double lDb = std::copysign (10.0 * std::pow (std::abs (lk) / 10.0, t.lowPow), lk);
            const double hDb = std::copysign (10.0 * std::pow (std::abs (hk) / 10.0, t.highPow), hk);
            dcLp = Biquad::make (Biquad::Kind::lowPass1, osRate, std::max (t.dcHz, 0.01), 0.7);
            splitDc = t.dcHz > 0.0 && lDb > 0.0;
            low = lDb >= 0.0 ? Biquad::make (Biquad::Kind::lowShelf, osRate, t.lowHz * lf, t.lowQ, lDb * t.lowPerDb)
                             : Biquad::make (Biquad::Kind::lowShelf, osRate, t.lowCutHz * lf, t.lowCutQ, lDb * t.lowCutPerDb);
            high = hDb >= 0.0 ? Biquad::make (Biquad::Kind::highShelf, osRate, t.highHz * hf, t.highQ, hDb * t.highPerDb)
                              : Biquad::make (Biquad::Kind::highShelf, osRate, t.highCutHz * hf, t.highCutQ, hDb * t.highCutPerDb);
            lp = Biquad::make (Biquad::Kind::lowPass, rate, std::min (t.lpHz, rate * 0.45), t.lpQ);
            noiseLp = Biquad::make (Biquad::Kind::lowPass1, rate, t.hissHz, 0.7);
            dcBlock = Biquad::make (Biquad::Kind::highPass, rate, 5.0, 0.7);
        }

        void process (float* const* data, int numChannels, int numSamples)
        {
            const auto& t = tuning();
            const double inGain = dbToGain (std::clamp (settings.driveDb, -15.0, 15.0));
            const double midGain = dbToGain (std::clamp (settings.outputDb, -15.0, 15.0));
            const double outGain = dbToGain (t.outDb);
            const double wet = std::pow (std::clamp (settings.blend, 0.0, 100.0) / 100.0, t.blendPow), dry = 1.0 - wet;
            const double osRate = rate * Oversampler::os;
            const double att = 1.0 - std::exp (-1.0 / (std::max (0.01, t.attackMs) * 0.001 * osRate));
            const double rel = 1.0 - std::exp (-1.0 / (std::max (0.01, t.releaseMs) * 0.001 * osRate));
            const double hissGain = settings.hiss ? dbToGain (t.hissDb) * std::sqrt (3.0) : 0.0;

            for (int c = 0; c < numChannels && c < (int) channels.size(); ++c)
            {
                auto& st = channels[(size_t) c];
                float* x = data[c];

                for (int i = 0; i < numSamples; ++i)
                {
                    const double in = x[i];
                    double v = settings.mic ? st.micTop.run (micTop, st.mic.run (mic, in)) : in;
                    v = st.air.run (air, st.bump.run (bump, st.hp.run (hp, v * inGain)));
                    st.upHist[(size_t) st.upPos] = v;
                    double outAcc = 0.0;

                    for (int p = 0; p < Oversampler::os; ++p)
                    {
                        double u = 0.0;

                        for (int k = 0; k < Oversampler::phaseTaps; ++k)
                            u += ovs.fir[(size_t) (p + k * Oversampler::os)] * st.upHist[(size_t) ((st.upPos - k + Oversampler::phaseTaps) % Oversampler::phaseTaps)];

                        u = stage (t.first, u, t.first.bias);
                        const double dc = splitDc ? st.dcLp.run (dcLp, u) : 0.0;
                        u = st.high.run (high, st.low.run (low, u - dc) + dc) * midGain;

                        const double level = std::abs (u);
                        st.env += (level > st.env ? att : rel) * (level - st.env);
                        const double y = stage (t.second, u, t.second.bias + t.followBias * st.env);

                        st.downHist[(size_t) st.downPos] = y;
                        st.downPos = (st.downPos + 1) % Oversampler::taps;

                        if (p == 0)
                            for (int k = 0; k < Oversampler::taps; ++k)
                                outAcc += ovs.fir[(size_t) k] * st.downHist[(size_t) ((st.downPos - 1 - k + 2 * Oversampler::taps) % Oversampler::taps)];
                    }

                    st.upPos = (st.upPos + 1) % Oversampler::phaseTaps;
                    double w = st.lp.run (lp, st.dc.run (dcBlock, outAcc / Oversampler::os)) * outGain;

                    if (hissGain > 0.0)
                        w += st.noise.run (noiseLp, hissGain * nextNoise (st));

                    st.dryLine[(size_t) st.dryPos] = in;
                    const double d = st.dryLine[(size_t) ((st.dryPos + 1) % dryLen)];
                    st.dryPos = (st.dryPos + 1) % dryLen;
                    x[i] = (float) (dry * d + wet * w);
                }
            }
        }

    private:
        static constexpr int dryLen = Oversampler::latency + 1;

        struct Channel
        {
            BiquadState mic, micTop, bump, air, hp, dcLp, low, high, lp, dc, noise;
            std::array<double, Oversampler::phaseTaps> upHist {};
            std::array<double, Oversampler::taps> downHist {};
            std::array<double, dryLen> dryLine {};
            int upPos = 0, downPos = 0, dryPos = 0;
            double env = 0.0;
            uint32_t seed = 0x2545F491u;
        };

        // white noise -1..1 (xorshift), same sequence on every render
        static double nextNoise (Channel& st)
        {
            st.seed ^= st.seed << 13; st.seed ^= st.seed >> 17; st.seed ^= st.seed << 5;
            return st.seed / 2147483648.0 - 1.0;
        }

        double rate = 44100.0;
        Settings settings;
        Biquad mic, micTop, bump, air, hp, dcLp, low, high, lp, noiseLp, dcBlock;
        bool splitDc = false;
        Oversampler ovs;
        std::vector<Channel> channels;
    };
}
