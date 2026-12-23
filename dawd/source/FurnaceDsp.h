#pragma once

// Signal path of the built-in "Furnace" (heavy compressor and distortion)
// without engine or JUCE dependencies (the plugin in Furnace.cpp wraps it;
// an offline harness can run it on raw samples).
//
//   in -> high pass -> low pass -> Squash gain -> compressor (peak
//      detector, high ratio, soft knee; deep gain reduction recovers
//      slowly) -> 4x up -> shaper (square and soft cube) -> Grit gain
//      -> clipper (soft knee, bias) -> 4x down -> DC block -> output
//      gain -> blend with dry
//
// The bigger sibling "Blast Furnace" uses the same path with three more
// controls: Shade (a low pass after the clipper, with a level drop and a
// second, steeper stage at its dark end; it runs oversampled, so its slope holds up to the top of the
// audio band), the fast recovery mode (shorter release and quicker slow
// recovery) and an equal-power blend instead of a linear one.
//
// Squash is the gain into the compressor: its output stays near the same
// level, so more Squash brings up the quiet parts, makes the attack faster
// and, from about Squash 6 up, holds the deep gain reduction after a loud
// hit for a few hundred milliseconds before it lets go (pumping).
// A loud hit out of quiet is different: the gain reduction jumps to a fixed
// depth (the same for every Squash), stays there for a time (a little
// longer with more Squash) while it drifts up a little, then lets go fast.
// Below about Squash 6 the jump comes a millisecond late: the first
// millisecond of the hit is only compressed as usual. Its next few
// milliseconds are pushed down much further (from about Squash 6 up, deeper
// and longer with more Squash). A loud hit during the hold (from about
// Squash 9 at 0 dBFS) starts it again for about a second, almost flat; so
// does one shortly after the hold, while the reduction is still deep.
// Grit is the gain after the compressor into the clipper: from clean to a
// square wave. The shaper between them adds the even harmonics of the
// compressed signal.
//
// Every number lives in Tuning, fitted to measurements in one search over
// all settings. The wet path has the latency of the oversampler; the dry
// path is delayed by the same amount.

#include "SaturatorDsp.h"

#include <array>
#include <cmath>
#include <vector>
#include <algorithm>

namespace dawd::furnace
{
    using saturator::Biquad;
    using saturator::BiquadState;
    using saturator::Oversampler;

    struct Settings
    {
        double squash = 3.0;     // 0..10
        double grit = 2.0;       // 0..10
        double blend = 100.0;    // 0..100 %
        double shadeHz = 20000.0; // 500..20000 Hz; 20000 = no low pass
        bool fastRecovery = false;
        bool equalPowerBlend = false;
    };

    struct Tuning
    {
        // voicing before the compressor
        double hpHz = 50.4146, hpQ = 0.617882, lpHz = 19165.2, lpQ = 0.616833;
        // gain into the compressor (dB): squashDb * (squash / 10)^squashPow
        double squashDb = 36.4203, squashPow = 0.941454;
        // compressor: threshold (dBFS of the peak), ratio, knee width (dB)
        double threshDb = -25.5869, ratio = 10.549, kneeDb = 6.18131;
        // attack (ms) at Squash 0 and its factor at Squash 10 (log scale)
        double attackMs = 0.252128, attackTop = 0.0171734;
        // release (ms) at Squash 0 and its factor at Squash 10
        double releaseMs = 95.583, releaseTop = 0.969328;
        // gain reduction deeper than holdDb - holdPer * squash (0..10)
        // recovers only at slowDbPerS, then at the release
        double holdDb = 40.4134, holdPer = -0.49645, slowDbPerS = 9.00859;
        // a hit out of quiet: when the target rises latchOnDb above baseW
        // times a follower of the gain reduction (time constant baseMs), the
        // reduction jumps to latchDb and is held for holdMs * holdTop^(squash
        // / 10), drifting down at driftDbPerS plus driftAcc per second of the
        // hold; then it lets go at the release (not at slowDbPerS). The jump
        // waits waitMs minus waitPer per Squash step (not below zero).
        double latchOnDb = 32.2968, baseW = 1.09548, baseMs = 134.382, latchDb = 54.5869;
        double holdMs = 592.116, holdTop = 1.36299, driftDbPerS = 2.26961, driftAcc = 20.4539;
        double waitMs = 3.80016, waitPer = 0.578392;
        // the first dipMs of such a hit (dipMs at Squash 10, dipMsPer less
        // per Squash step below) go deeper by the highest target so far minus
        // dipOffDb, plus dipDbPerMs per millisecond
        double dipOffDb = 25.2378, dipMs = 9.2013, dipMsPer = 1.25301, dipDbPerMs = 0.252935;
        // a loud hit during the hold (RMS of the signal into the compressor,
        // time constant rmsMs, at least reholdDb; at least reArmMs into the
        // hold) starts it again at latchDb for holdLongMs, drifting at
        // driftLongDbPerS plus driftLongAcc per second; after a hold has let
        // go, such a hit does the same while the reduction is still at least
        // reLateDb
        double reholdDb = 28.7544, rmsMs = 2.88992, reArmMs = 15.1972, reLateDb = 36.5946;
        double holdLongMs = 1058.78, driftLongDbPerS = 1.03075, driftLongAcc = 7.93823;
        // shaper: gain into it, square term, knee of the soft cube
        double shapeGain = 17.6512, even = 0.0650131, oddKnee = 3.98064;
        // clipper: gain (dB) gritDb0 + gritDb * (grit / 10)^gritPow,
        // sharpness of the knee, bias
        double gritDb0 = 14.7477, gritDb = 31.0563, gritPow = 0.990905, clipSharp = 6.55336, clipBias = 0.146918;
        // gain after the clipper (dB)
        double outDb = -9.63738;
        // Shade: low pass (biquad, Q) after the clipper, at the oversampled
        // rate; corner 20 kHz * shadeFactor * (shadeHz / 20 kHz)^shadeExp;
        // level drop shadeLossDb * pos^shadePow, pos = 0 at 20 kHz and 1 at
        // 500 Hz (log scale)
        double shadeFactor = 0.876129, shadeExp = 0.851846, shadeQ = 0.861168, shadeLossDb = 5.05679, shadePow = 5.22116;
        // Shade near its dark end: the corner rises by the factor
        // 1 + shadeBend * pos^shadeBendPow; a second low pass (biquad,
        // shade2Q, corner 20 kHz * shade2Factor * (shadeHz / 20 kHz)^shade2Exp)
        // after the first is blended in by shade2Mix * pos^shade2MixPow (the
        // rest of the first one stays: steep after the corner, flatter above)
        double shadeBend = 1.31884, shadeBendPow = 6.55249, shade2Factor = 1.69044, shade2Exp = 0.758674, shade2Q = 0.438276, shade2Mix = 0.792409, shade2MixPow = 1.57711;
        // fast recovery: factors on releaseMs and slowDbPerS, shift of the
        // limit for the slow recovery (dB)
        double fastRelease = 0.423341, fastSlow = 3.02773, fastHoldDb = -1.30465;
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }

    // Gain reduction (dB, >= 0) of the static curve for a level (dBFS)
    inline double reduction (const Tuning& t, double levelDb)
    {
        const double over = levelDb - t.threshDb, slope = 1.0 - 1.0 / std::max (1.0, t.ratio);
        const double w = std::max (0.01, t.kneeDb);

        if (2.0 * over <= -w)
            return 0.0;

        if (2.0 * over < w)
            return slope * (over + 0.5 * w) * (over + 0.5 * w) / (2.0 * w);

        return slope * over;
    }

    // Shaper: bounded square term, soft cube; zero at rest
    inline double shape (const Tuning& t, double u)
    {
        const double g = std::max (1e-3, t.shapeGain), k = std::max (0.05, t.oddKnee);
        const double v = g * u;
        const double w = v + t.even * v * v / (1.0 + v * v);
        return k * std::tanh (w / k) / g;
    }

    // Clipper: soft knee at +-1, bias; zero at rest
    inline double clip (const Tuning& t, double u)
    {
        const double s = std::max (0.5, t.clipSharp);
        auto c = [s] (double x) { return x / std::pow (1.0 + std::pow (std::abs (x), s), 1.0 / s); };
        return c (u + t.clipBias) - c (t.clipBias);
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

            gr = base = holdAge = rms = dipTop = armAge = latchWait = 0.0;
            held = letGo = longHold = lateArm = false;
            dipAge = -1.0;
        }

        static int latencySamples()            { return Oversampler::latency; }

        void setSettings (const Settings& s)
        {
            settings = s;
            const auto& t = tuning();
            hp = Biquad::make (Biquad::Kind::highPass, rate, t.hpHz, t.hpQ);
            lp = Biquad::make (Biquad::Kind::lowPass, rate, std::min (t.lpHz, rate * 0.45), t.lpQ);
            dcBlock = Biquad::make (Biquad::Kind::highPass, rate, 5.0, 0.7);
            shadeOn = s.shadeHz < 19999.0;

            if (shadeOn)
            {
                const double fc = std::clamp (s.shadeHz, 500.0, 20000.0);
                const double pos = std::log (20000.0 / fc) / std::log (40.0);
                const double corner = 20000.0 * t.shadeFactor * std::pow (fc / 20000.0, t.shadeExp)
                                      * (1.0 + t.shadeBend * std::pow (pos, std::max (0.1, t.shadeBendPow)));
                const double corner2 = 20000.0 * t.shade2Factor * std::pow (fc / 20000.0, t.shade2Exp);
                shade = Biquad::make (Biquad::Kind::lowPass, rate * Oversampler::os, std::clamp (corner, 20.0, rate * 0.45), t.shadeQ);
                shade2 = Biquad::make (Biquad::Kind::lowPass, rate * Oversampler::os, std::clamp (corner2, 20.0, rate * 0.45), t.shade2Q);
                shade2Mix = std::clamp (t.shade2Mix * std::pow (pos, std::max (0.1, t.shade2MixPow)), 0.0, 1.0);
                shadeGain = dbToGain (-t.shadeLossDb * std::pow (pos, std::max (0.1, t.shadePow)));
            }
        }

        void process (float* const* data, int numChannels, int numSamples)
        {
            const auto& t = tuning();
            const double sq = std::clamp (settings.squash, 0.0, 10.0) / 10.0;
            const double gk = std::clamp (settings.grit, 0.0, 10.0) / 10.0;
            const double inGain = dbToGain (t.squashDb * std::pow (sq, std::max (0.1, t.squashPow)));
            const double gritGain = dbToGain (t.gritDb0 + t.gritDb * std::pow (gk, std::max (0.1, t.gritPow)));
            const double outGain = dbToGain (t.outDb);
            const double mix = std::clamp (settings.blend, 0.0, 100.0) / 100.0;
            const double halfPi = 1.57079632679489662;
            const double wet = settings.equalPowerBlend ? std::sin (halfPi * mix) : mix;
            const double dry = settings.equalPowerBlend ? (mix >= 1.0 ? 0.0 : std::cos (halfPi * mix)) : 1.0 - mix;
            const bool fast = settings.fastRecovery;
            const double attMs = t.attackMs * std::pow (std::max (1e-3, t.attackTop), sq);
            const double relMs = t.releaseMs * std::pow (std::max (1e-3, t.releaseTop), sq) * (fast ? t.fastRelease : 1.0);
            const double att = 1.0 - std::exp (-1.0 / (std::max (0.01, attMs) * 0.001 * rate));
            const double rel = 1.0 - std::exp (-1.0 / (std::max (0.1, relMs) * 0.001 * rate));
            const double hold = t.holdDb - t.holdPer * 10.0 * sq + (fast ? t.fastHoldDb : 0.0);
            const double slow = std::max (0.0, t.slowDbPerS) * (fast ? t.fastSlow : 1.0) / rate;
            const double dt = 1.0 / rate;
            const double baseCoef = 1.0 - std::exp (-1.0 / (std::max (0.1, t.baseMs) * 0.001 * rate));
            const double rmsCoef = 1.0 - std::exp (-1.0 / (std::max (0.01, t.rmsMs) * 0.001 * rate));
            const double reholdSq = std::pow (10.0, t.reholdDb / 10.0);
            const double dipLen = std::max (0.0, t.dipMs - t.dipMsPer * (10.0 - 10.0 * sq)) * 0.001;
            const double holdLen = t.holdMs * 0.001 * std::pow (std::max (0.1, t.holdTop), sq);
            const double waitLen = std::max (0.0, t.waitMs - t.waitPer * 10.0 * sq) * 0.001;
            auto jump = [&]
            {
                gr = std::max (gr, t.latchDb);
                dipAge = 0.0;
                dipTop = 0.0;
            };

            const int chans = std::min (numChannels, (int) channels.size());

            for (int i = 0; i < numSamples; ++i)
            {
                // one detector for all channels (linked: the image stays)
                double peak = 0.0;

                for (int c = 0; c < chans; ++c)
                {
                    auto& st = channels[(size_t) c];
                    st.in = data[c][i];
                    st.v = st.lp.run (lp, st.hp.run (hp, st.in)) * inGain;
                    peak = std::max (peak, std::abs (st.v));
                }

                const double target = reduction (t, 20.0 * std::log10 (peak + 1e-9));
                rms += rmsCoef * (peak * peak - rms);

                if (! held && target - t.baseW * base >= t.latchOnDb)
                {
                    held = true;
                    longHold = lateArm = false;
                    holdAge = 0.0;
                    armAge = 0.0;
                    latchWait = waitLen;

                    if (latchWait <= 0.0)
                        jump();
                }
                else if (rms >= reholdSq && ((held && armAge * 1000.0 >= t.reArmMs) || (lateArm && gr >= t.reLateDb)))
                {
                    held = longHold = true;
                    lateArm = letGo = false;
                    holdAge = 0.0;
                    gr = std::max (gr, t.latchDb);
                }

                if (latchWait > 0.0)
                {
                    latchWait -= dt;

                    if (latchWait <= 0.0)
                        jump();
                }

                if (held)
                    armAge += dt;

                double dip = 0.0;

                if (dipAge >= 0.0)
                {
                    if (dipAge < dipLen)
                    {
                        dipTop = std::max (dipTop, target);
                        dip = std::max (0.0, dipTop - t.dipOffDb) + t.dipDbPerMs * 1000.0 * dipAge;
                        dipAge += dt;
                    }
                    else
                        dipAge = -1.0;
                }

                if (target > gr)
                {
                    gr += att * (target - gr);
                    letGo = false;
                }
                else if (held)
                {
                    const double drift = longHold ? t.driftLongDbPerS + t.driftLongAcc * holdAge
                                                  : t.driftDbPerS + t.driftAcc * holdAge;
                    gr = std::max (target, gr - std::max (0.0, drift) * dt);
                    holdAge += dt;

                    if (holdAge >= (longHold ? t.holdLongMs * 0.001 : holdLen))
                    {
                        held = false;
                        letGo = lateArm = true;
                    }
                }
                else if (gr > hold && ! letGo)
                    gr = std::max (target, gr - slow);
                else
                {
                    gr += rel * (target - gr);
                    letGo = letGo && gr > hold;
                }

                base += baseCoef * (gr - base);
                lateArm = lateArm && gr >= t.reLateDb;

                const double g = dbToGain (-gr - dip);

                for (int c = 0; c < chans; ++c)
                {
                    auto& st = channels[(size_t) c];
                    const double in = st.in;
                    st.upHist[(size_t) st.upPos] = st.v * g;
                    double outAcc = 0.0;

                    for (int p = 0; p < Oversampler::os; ++p)
                    {
                        double u = 0.0;

                        for (int k = 0; k < Oversampler::phaseTaps; ++k)
                            u += ovs.fir[(size_t) (p + k * Oversampler::os)] * st.upHist[(size_t) ((st.upPos - k + Oversampler::phaseTaps) % Oversampler::phaseTaps)];

                        double y = clip (t, shape (t, u) * gritGain);

                        if (shadeOn)
                        {
                            const double y1 = st.shade.run (shade, y);
                            y = ((1.0 - shade2Mix) * y1 + shade2Mix * st.shade2.run (shade2, y1)) * shadeGain;
                        }

                        st.downHist[(size_t) st.downPos] = y;
                        st.downPos = (st.downPos + 1) % Oversampler::taps;

                        if (p == 0)
                            for (int k = 0; k < Oversampler::taps; ++k)
                                outAcc += ovs.fir[(size_t) k] * st.downHist[(size_t) ((st.downPos - 1 - k + 2 * Oversampler::taps) % Oversampler::taps)];
                    }

                    st.upPos = (st.upPos + 1) % Oversampler::phaseTaps;
                    const double w = st.dc.run (dcBlock, outAcc / Oversampler::os) * outGain;

                    st.dryLine[(size_t) st.dryPos] = in;
                    const double d = st.dryLine[(size_t) ((st.dryPos + 1) % dryLen)];
                    st.dryPos = (st.dryPos + 1) % dryLen;
                    data[c][i] = (float) (dry * d + wet * w);
                }
            }
        }

    private:
        static constexpr int dryLen = Oversampler::latency + 1;

        struct Channel
        {
            BiquadState hp, lp, dc, shade, shade2;
            std::array<double, Oversampler::phaseTaps> upHist {};
            std::array<double, Oversampler::taps> downHist {};
            std::array<double, dryLen> dryLine {};
            int upPos = 0, downPos = 0, dryPos = 0;
            double in = 0.0, v = 0.0;
        };

        double rate = 44100.0, gr = 0.0, base = 0.0, holdAge = 0.0, rms = 0.0, dipTop = 0.0, dipAge = -1.0, armAge = 0.0, latchWait = 0.0;
        bool held = false, letGo = false, longHold = false, lateArm = false;
        Settings settings;
        Biquad hp, lp, dcBlock, shade, shade2;
        bool shadeOn = false;
        double shadeGain = 1.0, shade2Mix = 0.0;
        Oversampler ovs;
        std::vector<Channel> channels;
    };
}
