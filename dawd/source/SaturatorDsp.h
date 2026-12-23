#pragma once

// Signal path of the built-in "Saturator" without engine or JUCE
// dependencies (the plugin in Saturator.cpp wraps it; an offline harness
// can run it on raw samples).
//
//   in -> character EQ -> tilt -> low cut -> drive gain -> 4x up
//      -> block after a loud passage -> gain of the feedback loop
//      -> input curve per side (points of its slope) -> shaper with a level
//      follower (bias + sag), a square term before the knee that levels off
//      and one after the knee, plus a fine correction table around the operating point -> high cut -> 4x down
//      -> DC block -> level match per drive -> output gain -> blend with
//      dry -> output (the output gain only turns the wet signal: at blend 0
//      the dry signal passes unchanged)
//
// "Hot" adds drive and its level match, scales the level follower and the
// sharpness of the shaper, and lets a share of the shaper input through
// unclipped (per character).
//
// The feedback loop measures the shaper output and turns the gain before
// the shaper down when the output passes a knee: loud input drives the
// shaper less. Detector and gain each have their own time, so after a
// level step the gain can swing past its new value (per character; off
// when fbSag is 0).
//
// "Round" and "Raw" take another way between the oversamplers (TwoStage):
//
//   block after a loud passage -> first curve -> plus a slow offset
//      -> second curve -> high pass
//
// The first curve is not symmetric, so its output carries an offset that
// follows the level. A resonant low pass picks up that offset and hands it
// (its low pass and band pass output) to the second curve as a bias, and a
// fast follower of the level adds its own share: the switching point moves
// with the level, and after a note starts the sound dips and swings back.
// The high pass behind the second curve tilts the flat parts of the clipped
// wave, which shapes the harmonics of low notes.
//
// After a loud passage the quiet signal can be held down for a while: a
// slow peak follower against the peak of the current half wave; once the
// slow level has come down, the gain comes back quickly (per character;
// off when blkSag is 0).
//
// The wet path is one sample later than the dry path (the 4x filters are
// compensated for the dry signal up to that sample); the plugin reports
// the rest as latency.
//
// Every number of a character lives in one table (Character); they were
// fitted to measurements of the tone shapes it should have. The shaper
// numbers, the input curve and the correction table were last fitted
// together (one search over all of them, on tones, sweeps and bursts).
// "Round" and "Raw" were fitted on their own with the two stages: one search
// over all their numbers and both curves, on the waveforms of bass lines,
// note starts and tones per level at several drives.

#include <array>
#include <cmath>
#include <vector>
#include <algorithm>

namespace dawd::saturator
{
    constexpr double pi = 3.14159265358979323846;

    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;

        enum class Kind { lowPass, highPass, peak, lowShelf, highShelf, lowPass1 };

        static Biquad make (Kind kind, double rate, double f, double q, double gainDb = 0.0)
        {
            f = std::clamp (f, 1.0, rate * 0.49);
            const double A = std::pow (10.0, gainDb / 40.0), w = 2 * pi * f / rate;
            const double cw = std::cos (w), sw = std::sin (w), al = sw / (2 * q);
            double b[3] {}, a[3] {};

            switch (kind)
            {
                case Kind::lowPass:  b[0] = (1 - cw) / 2; b[1] = 1 - cw; b[2] = (1 - cw) / 2; a[0] = 1 + al; a[1] = -2 * cw; a[2] = 1 - al; break;
                case Kind::highPass: b[0] = (1 + cw) / 2; b[1] = -(1 + cw); b[2] = (1 + cw) / 2; a[0] = 1 + al; a[1] = -2 * cw; a[2] = 1 - al; break;
                case Kind::peak:     b[0] = 1 + al * A; b[1] = -2 * cw; b[2] = 1 - al * A; a[0] = 1 + al / A; a[1] = -2 * cw; a[2] = 1 - al / A; break;
                case Kind::lowShelf:
                {
                    const double sa = 2 * std::sqrt (A) * al;
                    b[0] = A * ((A + 1) - (A - 1) * cw + sa); b[1] = 2 * A * ((A - 1) - (A + 1) * cw); b[2] = A * ((A + 1) - (A - 1) * cw - sa);
                    a[0] = (A + 1) + (A - 1) * cw + sa; a[1] = -2 * ((A - 1) + (A + 1) * cw); a[2] = (A + 1) + (A - 1) * cw - sa;
                    break;
                }
                case Kind::highShelf:
                {
                    const double sa = 2 * std::sqrt (A) * al;
                    b[0] = A * ((A + 1) + (A - 1) * cw + sa); b[1] = -2 * A * ((A - 1) + (A + 1) * cw); b[2] = A * ((A + 1) + (A - 1) * cw - sa);
                    a[0] = (A + 1) - (A - 1) * cw + sa; a[1] = 2 * ((A - 1) - (A + 1) * cw); a[2] = (A + 1) - (A - 1) * cw - sa;
                    break;
                }
                case Kind::lowPass1:
                {
                    const double k = std::tan (pi * f / rate);
                    b[0] = b[1] = k / (1 + k); a[0] = 1; a[1] = (k - 1) / (k + 1);
                    break;
                }
            }

            Biquad q2;
            q2.b0 = b[0] / a[0]; q2.b1 = b[1] / a[0]; q2.b2 = b[2] / a[0]; q2.a1 = a[1] / a[0]; q2.a2 = a[2] / a[0];
            return q2;
        }

        // Two poles (fp, qp) and two zeros (fz, qz), unity gain at DC:
        // (s^2/wz^2 + s/(wz qz) + 1) / (s^2/wp^2 + s/(wp qp) + 1), bilinear
        // with each frequency prewarped
        static Biquad makePoleZero (double rate, double fp, double qp, double fz, double qz)
        {
            const double kp = 1.0 / std::tan (pi * std::clamp (fp, 1.0, rate * 0.49) / rate);
            const double kz = 1.0 / std::tan (pi * std::clamp (fz, 1.0, rate * 0.49) / rate);
            const double a0 = kp * kp + kp / qp + 1, a1 = 2 - 2 * kp * kp, a2 = kp * kp - kp / qp + 1;
            const double b0 = kz * kz + kz / qz + 1, b1 = 2 - 2 * kz * kz, b2 = kz * kz - kz / qz + 1;
            Biquad q2;
            q2.b0 = b0 / a0; q2.b1 = b1 / a0; q2.b2 = b2 / a0; q2.a1 = a1 / a0; q2.a2 = a2 / a0;
            return q2;
        }

        Biquad scaled (double gain) const
        {
            Biquad q2 = *this;
            q2.b0 *= gain; q2.b1 *= gain; q2.b2 *= gain;
            return q2;
        }
    };

    // Filter state of one channel (direct form II transposed)
    struct BiquadState
    {
        double z1 = 0, z2 = 0;

        double run (const Biquad& c, double x)
        {
            const double y = c.b0 * x + z1;
            z1 = c.b1 * x - c.a1 * y + z2;
            z2 = c.b2 * x - c.a2 * y;
            return y;
        }
    };

    // Two stages with a slow offset between them ("Round" and "Raw")
    struct TwoStage
    {
        static constexpr int firstPoints = 19, secondPoints = 36;
        // points of a curve: |u| = 0.15 * 2^(k / perOctave), first point shared
        // by both sides, then the positive and the negative side
        static constexpr double firstLevel = 0.15, firstPerOctave = 2.0, secondPerOctave = 4.0;
        // follower of the input level: bias = followBias * level^followPow;
        // followSide weighs the positive against the negative half waves
        double attackMs, releaseMs, followBias, followSide, followPow;
        // resonant low pass (Hz, damping) on the output of the first curve and
        // the shares of its low pass and band pass output in the bias
        double slowHz, slowDamp, slowLow, slowBand;
        double bias, highPassHz;
        std::array<double, 2 * firstPoints - 1> first;
        std::array<double, 2 * secondPoints - 1> second;

        // Curve through its points: straight through zero up to the first
        // point, constant beyond the last one, in between a cubic per
        // interval without a kink (kinks would add high harmonics)
        template <size_t N>
        static double curve (const std::array<double, N>& c, double perOctave, double u)
        {
            constexpr int points = ((int) N + 1) / 2;
            const double a = std::abs (u), sign = u >= 0 ? 1.0 : -1.0;

            if (a <= firstLevel)
                return c[0] * u / firstLevel;

            const auto at = [&] (int k) { return c[(size_t) (k == 0 ? 0 : (u >= 0 ? k : points - 1 + k))]; };
            const double position = perOctave * std::log2 (a / firstLevel);
            const int k = (int) position;

            if (k >= points - 1)
                return sign * at (points - 1);

            const double t = position - k, c0 = at (k), c1 = at (k + 1);
            const double slope0 = k == 0 ? c0 * 0.6931471805599453 / perOctave : 0.5 * (c1 - at (k - 1));
            const double slope1 = k + 2 < points ? 0.5 * (at (k + 2) - c0) : 0.0;
            const double d = c1 - c0;
            return sign * (c0 + t * (slope0 + t * (3.0 * d - 2.0 * slope0 - slope1 + t * (slope0 + slope1 - 2.0 * d))));
        }
    };

    // One character: input EQ, gain staging, shaper and its level follower
    struct Character
    {
        const char* name;
        // input EQ: high pass (Hz, Q), bell (Hz, dB, Q), high shelf (Hz, dB)
        double eqHpHz, eqHpQ, eqPeakHz, eqPeakDb, eqPeakQ, eqShelfHz, eqShelfDb;
        // gain before the shaper: dB at drive 0, dB per drive step (0..10)
        double preDb, preDbPerDrive;
        // gain after the shaper (dB) and the level match per drive step (dB, for "Auto")
        double postDb, matchDbPerDrive;
        // shaper: knee level and sharpness of the positive and negative side,
        // static bias, square term before the knee, square term after the knee
        // (even harmonics at low level; bounded by the knee, so it also bends
        // one side of the clipped curve down or up)
        double kneePos, sharpPos, kneeNeg, sharpNeg, bias, even, evenPost;
        // level follower: shifts the bias (bias per unit level) and sags the gain
        double followBias, followSag, attackMs, releaseMs;
        // "Hot": extra drive (dB) and its level match (dB)
        double hotDb, hotMatchDb;
        // level where the square term before the knee levels off (0 = plain
        // square term): even * u^2 / (1 + (u / evenKnee)^2)
        double evenKnee = 0.0;
        // input curve before the shaper, per side: log of the slope at the
        // levels warpLevel (0 = slope 1 = no change); between the levels the
        // slope runs linearly, so the curve stays monotonic
        std::array<double, 11> warpPos {}, warpNeg {};
        // "Hot" is more than extra drive: it scales the level follower (bias
        // and sag) and the sharpness of both sides, and lets a share of the
        // shaper input through unclipped
        double hotFollow = 1.0, hotSharp = 1.0, hotLeak = 0.0;
        // level control with feedback: a detector on the shaper output
        // (attack/release ms) sets a gain before the shaper, 1 / (1 + fbSag *
        // level above fbKnee), which follows with its own time (fbGainMs, 0 =
        // at once); detector and gain make a loop that can swing past its new
        // value
        double fbSag = 0.0, fbAttackMs = 10.0, fbReleaseMs = 100.0, fbGainMs = 0.0, fbKnee = 0.0;
        // fine correction of the shaper curve, per side: values added to the
        // curve at the distances fixLevel (k) from the operating point at rest,
        // linear in between, constant beyond the last point (all 0 = off). It
        // carries the structure of the harmonics over level that the smooth
        // curve cannot follow (notches and jumps); the detector of the
        // feedback loop sees the smooth curve only. Points the fit signals
        // hardly reach must stay in line with their neighbours: the fit leaves
        // them free, and a louder input plays them at full size
        std::array<double, 96> fixNeg {}, fixPos {};
        // block after a loud passage: a slow peak follower (blkAttackMs,
        // blkReleaseMs) on the shaper input against the peak of the current
        // half wave; while the slow level stays above blkRatio times that peak
        // (plus blkKnee), the gain before the shaper drops to 1 / (1 + blkSag *
        // excess^blkPow). A steady tone never blocks (its half waves reach the
        // slow peak); after a level drop the quiet signal is held down until
        // the slow level has come down, then comes back quickly (0 = off)
        double blkSag = 0.0, blkPow = 2.0, blkRatio = 1.5, blkKnee = 0.0, blkAttackMs = 1.0, blkReleaseMs = 15.0;
        // set: the two stages take the place of everything between the
        // oversamplers but the block after a loud passage; EQ, gain,
        // level match and the gains of "Hot" stay
        const TwoStage* twoStage = nullptr;
    };

    // Distances of the correction points: 0.01 * 2^(k/8), 0.75 dB apart
    inline double fixLevel (int k)                  { return 0.01 * std::exp2 (k / 8.0); }

    // Correction of one side at the distance a >= 0
    inline double fixAt (const std::array<double, 96>& t, double a)
    {
        if (a <= 0.01)
            return t[0] * a / 0.01;

        const int k = (int) (8.0 * std::log2 (a / 0.01));

        if (k >= (int) t.size() - 1)
            return t.back();

        const double a0 = fixLevel (k), a1 = fixLevel (k + 1);
        return t[(size_t) k] + (t[(size_t) k + 1] - t[(size_t) k]) * std::clamp ((a - a0) / (a1 - a0), 0.0, 1.0);
    }

    // Levels of the input curve points: 0.003 * 2^k
    inline double warpLevel (int k)                 { return 0.003 * std::ldexp (1.0, k); }

    // Input curve of one side, integrated from its slopes
    struct Warp
    {
        std::array<double, 11> slope {}, sum {};

        void set (const std::array<double, 11>& logSlope)
        {
            double prevA = 0.0, prevG = 1.0, acc = 0.0;

            for (size_t k = 0; k < slope.size(); ++k)
            {
                const double a = warpLevel ((int) k);
                slope[k] = std::exp (logSlope[k]);
                acc += 0.5 * (prevG + slope[k]) * (a - prevA);
                sum[k] = acc;
                prevA = a; prevG = slope[k];
            }
        }

        double operator() (double a) const
        {
            double prevA = 0.0, prevG = 1.0, prevS = 0.0;

            for (size_t k = 0; k < slope.size(); ++k)
            {
                const double ak = warpLevel ((int) k);

                if (a < ak)
                {
                    const double d = a - prevA;
                    return prevS + prevG * d + 0.5 * (slope[k] - prevG) / (ak - prevA) * d * d;
                }

                prevA = ak; prevG = slope[k]; prevS = sum[k];
            }

            return prevS + prevG * (a - prevA);
        }
    };

    // Row of a character with two stages: input EQ (as in Character), gain
    // before the curves (dB, dB per drive step), level match per drive step,
    // "Hot" (dB, level match dB); block after a loud passage (blkSag ... blkReleaseMs)
    inline Character twoStageCharacter (const char* name, const std::array<double, 12>& v, const TwoStage& stages,
                                         const std::array<double, 6>& block = {})
    {
        Character c {};
        c.name = name;
        c.eqHpHz = v[0]; c.eqHpQ = v[1]; c.eqPeakHz = v[2]; c.eqPeakDb = v[3]; c.eqPeakQ = v[4]; c.eqShelfHz = v[5]; c.eqShelfDb = v[6];
        c.preDb = v[7]; c.preDbPerDrive = v[8]; c.matchDbPerDrive = v[9]; c.hotDb = v[10]; c.hotMatchDb = v[11];
        c.postDb = -13.2;   // the curves already carry the output level
        c.blkSag = block[0]; c.blkPow = block[1]; c.blkRatio = block[2]; c.blkKnee = block[3]; c.blkAttackMs = block[4]; c.blkReleaseMs = block[5];
        c.twoStage = &stages;
        return c;
    }

    // Fitted characters (see the comment at the top). Order = index of the
    // "Character" parameter.
    inline std::array<Character, 5>& characters()
    {
        static const TwoStage roundStages {
            1, 30, 0, 0, 1,
            2.214, 0.4783, 0.2087, 0.9761, 0, 14.95,
            { { 0.15, 0.2078, 0.2862, 0.365, 0.4853, 0.6345, 0.8303, 1.063, 1.264, 1.523, 2.07, 2.279,
                    2.532, 2.962, 3.99, 12.83, 15.7, 37, 33.89, 0.2113, 0.2976, 0.417, 0.6024, 0.8999,
                    1.518, 2.887, 4.556, 5.005, 7.044, 7.843, 8.207, 8.764, 11.07, 25.13, 27.63, 45.89,
                    47.72 } },
            { { 0.05884, 0.07045, 0.08458, 0.1015, 0.1251, 0.1586, 0.1949, 0.241, 0.2996, 0.3726, 0.4704, 0.5831,
                    0.6849, 0.771, 0.8201, 0.8636, 0.8527, 0.8218, 0.7069, 0.6476, 0.6297, 0.6422, 0.6489, 0.6456,
                    0.5819, 0.5521, 0.6087, 0.6039, 0.5901, 0.6, 0.5934, 0.5652, 0.4846, 0.2622, 0.06724, -0.1276,
                    0.06996, 0.08317, 0.09887, 0.1165, 0.1381, 0.1625, 0.1905, 0.2217, 0.2578, 0.2972, 0.3369, 0.3771,
                    0.4114, 0.4409, 0.4659, 0.489, 0.5078, 0.5178, 0.5244, 0.5318, 0.4948, 0.485, 0.4962, 0.6831,
                    0.4646, 0.5794, 0.7227, 0.7241, 0.7405, 0.7818, 0.6596, 0.8559, 1.035, 0.7533, 0.2518 } } };
        static const TwoStage rawStages {
            10.52, 34.04, 0.5213, 0.1739, 1.234,
            10.14, 0.9488, -1.096, 0.03616, 0, 39.87,
            { { 0.15, 0.2206, 0.3302, 0.4936, 0.8553, 1.107, 1.103, 1.239, 2, 3.268, 5.941, 9.939,
                    16.16, 27.93, 41.96, 56.44, 94.4, 163.8, 270.6, 0.2066, 0.2821, 0.386, 0.5168, 0.6817,
                    0.8673, 1.123, 1.542, 1.7, 2.506, 2.724, 4.077, 4.745, 8.485, 11.63, 11.39, 11.46,
                    11.49 } },
            { { 0.1276, 0.1525, 0.1826, 0.2183, 0.2607, 0.3107, 0.356, 0.4097, 0.4577, 0.5068, 0.5405, 0.567,
                    0.5884, 0.5978, 0.6006, 0.6072, 0.6124, 0.6142, 0.6134, 0.6144, 0.6175, 0.6189, 0.6266, 0.6326,
                    0.6322, 0.6294, 0.6335, 0.6354, 0.6412, 0.632, 0.6201, 0.6129, 0.6294, 0.641, 0.6394, 0.6577,
                    0.1505, 0.1765, 0.2064, 0.2411, 0.2818, 0.3196, 0.3627, 0.3987, 0.4311, 0.4572, 0.4714, 0.5191,
                    0.5596, 0.5799, 0.5991, 0.6182, 0.6226, 0.613, 0.6085, 0.6042, 0.5987, 0.5912, 0.5931, 0.5949,
                    0.5961, 0.5969, 0.5975, 0.5978, 0.5981, 0.5982, 0.5983, 0.5984, 0.5985, 0.5985, 0.5986 } } };
        static std::array<Character, 5> table {{
            // name, eqHpHz, eqHpQ, eqPeakHz, eqPeakDb, eqPeakQ, eqShelfHz, eqShelfDb, preDb, preDbPerDrive, postDb,
            // matchDbPerDrive, kneePos, sharpPos, kneeNeg, sharpNeg, bias, even, evenPost, followBias, followSag,
            // attackMs, releaseMs, hotDb, hotMatchDb, evenKnee, { warpPos }, { warpNeg }, hotFollow, hotSharp, hotLeak,
            // fbSag, fbAttackMs, fbReleaseMs, fbGainMs, fbKnee, { fixNeg }, { fixPos },
            // blkSag, blkPow, blkRatio, blkKnee, blkAttackMs, blkReleaseMs (left out = defaults)
            { "Smooth", 22.97, 0.6936, 458.8, -0.1126, 0.2, 1.42e+04, 0.9838, -1.985, 3.293, -12.74, 1.582, 1, 31.26, 0.6564, 2.455, 0.05031, -0.236, -0.09552, 0.0964, 0.004848, 11.53, 20.86, 17.33, -2.887, 3.872, { 0.004083, -0.003681, -0.0005892, 0.001653, -0.002242, 0.001025, 0.002861, -0.01249, -0.04619, 0.7075, -0.1546 }, { -0.00351, -4.945e-05, -0.0001494, -0.001712, -5.374e-05, 0.0009444, -0.003326, 0.00242, 0.1449, -3.966, 0.8226 }, 0.7586, 1.48, 1.377e-05, 0, 10, 100, 0, 0, { 4.388e-06, 3.487e-06, 7.871e-06, 3.393e-06, 1.394e-05, 5.065e-06, 1.28e-05, -2.168e-06, -4.742e-06, 3.48e-06, -1.263e-05, 1.703e-06, -1.025e-05, -1.022e-05, -2.813e-06, -1.226e-05, -1.389e-05, -2.206e-05, -1.987e-05, -4.099e-05, -4.841e-05, -5.589e-05, -8.261e-05, -8.417e-05, -0.0001068, -0.000114, -0.0001354, -0.0001096, -8.933e-05, -5.399e-05, -3.499e-05, -1.379e-05, 2.719e-05, 1.977e-05, -3.104e-05, -0.0001236, -6.426e-05, 0.0001431, 0.0002817, 0.0001812, 0.0007538, 0.0001409, 0.0004455, -0.0004751, 0.0002086, -0.000273, -0.00044, -0.001894, -0.0004073, -0.0003124, -0.0002788, 0.0003572, 0.0006921, -0.003306, -0.006027, 0.002385, 0.001679, 0.02059, 0.0186, 0.04422, -0.001988, -0.01022, -0.01623, -0.009345, -0.02717, -0.01313, -0.00948, 0.002156, 0.01718, -0.009316, -0.00649, 0.01859, 0.004624, 0.03585, 0.007217, 0.02876, -0.01357, -0.0007679, 0.01799, 0.05588, 0.04619, 0.03459, -0.01584, -0.02307, -0.03733, 0.006709, -0.1443, 0.02796, 0.01936, 0.1369, 0.04396, -0.1095, 0.01629, -0.07457, -0.07457, -0.07457 }, { -2.989e-06, -1.403e-05, -7.875e-06, -6.758e-06, -6.546e-06, -2.799e-06, -8.247e-07, 1.674e-07, -9.13e-06, 1.451e-07, 8.664e-06, 1.488e-05, 2.052e-05, 2.56e-05, 3.006e-05, 4.408e-05, 5.286e-05, 5.369e-05, 5.881e-05, 7.548e-05, 8.665e-05, 9.432e-05, 0.0001214, 0.0001244, 0.0001478, 0.0001642, 0.0001714, 0.0001475, 0.000153, 0.0001425, 0.0001276, 0.0001338, 0.0001277, 0.0001566, 0.00018, 0.0002145, 0.0002269, 0.0002353, 0.0003771, 0.0003528, 0.0004194, 7.374e-05, -0.0001506, -0.0002112, -0.0003022, 0.0009389, -0.0005269, 0.0002808, -0.002577, -0.004814, -0.006748, -0.01261, -0.01118, -0.01479, -0.004817, -0.006281, 0.003084, 0.01028, 0.03866, 0.03488, -0.008886, -0.03618, -0.003905, -0.0123, -0.01278, 0.01305, -0.01426, 0.03377, 0.03594, 0.0815, 0.03128, 0.03644, -0.04901, 0.01812, 0.1092, -0.05527, -0.04089, -0.03589, -0.1683, 0.1205, -0.01101, -0.01827, 0.101, -0.04324, 0.1185, 0.05836, 0.03089, -0.1262, 0.03663, 0.02474, -0.02495, 0.06222, -0.03603, 0.1302, 0.1302, 0.1302 }, 0, 2, 1.5, 0, 1, 15 },
            { "Bright", 11.78, 0.4772, 914.1, -0.4452, 0.2, 1.115e+04, 3.538, 1.346, 3.303, -14.66, 1.24, 1, 9.408, 0.7739, 55.58, 0.06553, -0.004492, 0.1209, 0.3148, 0.1142, 19.19, 104.6, 19.27, -1.727, 0, { -0.002405, -4.69e-05, -0.001144, -0.0004128, 0.001746, 0.003168, 0.001978, 0.009259, 0.01236, 2.979, 0.1363 }, { 0.004065, 0.003757, 0.00033, 0.0004597, -0.001025, -0.003532, 0.005307, 0.02584, -0.001259, -0.01999, 0.001079 }, 0.5034, 1.778, 0.001687, 0.007016, 0.008866, 71.34, 15.51, 0.0263, { -0.0001335, -0.0001165, -0.0001687, -0.000183, -8.415e-05, -0.0001835, -0.0001919, -0.0002043, -0.0001715, -0.0002817, -0.0002386, -0.0002907, -0.0002225, -0.0003179, -0.0003348, -0.0003531, -0.0003863, -0.0004168, -0.0004058, -0.0004757, -0.0005298, -0.0005005, -0.0005831, -0.0006482, -0.000717, -0.0006684, -0.0005799, -0.0007113, -0.0005992, -0.0004639, -0.0005222, -0.0005465, -0.000864, -0.0009569, -0.001234, -0.001324, -0.001161, -0.001894, -0.001796, -0.001503, -0.001168, -0.003483, -0.002049, -0.003873, -0.003495, -0.002825, -0.005596, -0.00285, 0.001375, 0.009826, 0.007895, 0.0094, 0.03334, 0.01862, 0.04252, 0.05604, 0.02582, 0.04043, 0.0481, 0.07545, 0.1419, 0.02691, 0.02707, -0.009717, -0.08708, -0.4756, -0.01433, -0.07212, -0.04285, -0.695, -0.1879, 0.2179, -0.1998, 0.102, -0.4576, -0.3298, -0.6995, -0.5227, 0.3707, 0.07711, 0.002724, 0.8067, -1.002, 0.4133, -0.4577, -0.5712, -0.08296, -0.2643, -0.3346, 0.9854, 0.6675, -1.274, 0.0316, 0.4639, 0.4639, 0.4639 }, { 0.0001782, 0.000186, 0.0001936, 0.0001916, 0.0002356, 0.0002521, 0.0002437, 0.0002838, 0.0003094, 0.0003371, 0.0003292, 0.0003677, 0.0003995, 0.0004421, 0.0004163, 0.0005323, 0.0005104, 0.0005692, 0.0005699, 0.0006191, 0.0006635, 0.0007089, 0.0007507, 0.0008239, 0.0008325, 0.0008968, 0.001007, 0.0009982, 0.001071, 0.001137, 0.001226, 0.001316, 0.001274, 0.001535, 0.001656, 0.001648, 0.001728, 0.00179, 0.001866, 0.002536, 0.002426, 0.002609, 0.003349, 0.003222, 0.003464, 0.003939, 0.003933, 0.004789, 0.004182, 0.00713, 0.003468, 0.007463, 0.0003055, 0.007592, -0.004644, 0.009676, 0.002508, 0.01165, 0.007878, 0.008519, 0.01767, 0.01124, -0.004379, 0.03405, -0.00437, 0.0222, -0.01071, 0.008597, 0.007015, 0.01004, -0.01687, -0.01576, -0.01528, -1.776e-05, -0.01418, -0.03414, -0.0567, -0.1018, -0.07821, -0.02479, -0.1471, -0.1421, -0.103, -0.1879, -0.1447, -0.1711, -0.2126, -0.269, -0.2851, -0.2536, -0.366, 0.1509, 0.01588, 0.04179, 0.04179, 0.04179 }, 0.002408, 2.472, 2.14, 0.3625, 4.896, 80.24 },
            twoStageCharacter ("Round", { 18.6, 0.86, 425, 0.7, 0.45, 1.174e+04, -2.05, 6.35, 3.1, 1.43, 16.97, -2.636 }, roundStages),
            { "Thick", 24.65, 0.5139, 1503, -1.381, 0.2, 1.165e+04, 1.55, 3.623, 2.401, -14.38, 1.112, 1, 6.358, 0.9238, 2.747, 0.434, -0.3368, 0.03024, 0.08807, 0.1974, 0.7631, 35.33, 18.24, -3.986, 0.114, { -0.004053, -0.003092, 0.007505, 0.01195, 0.01762, 0.03507, 0.001642, -0.08697, 0.3191, -3.849, -2.659 }, { -0.005272, 0.008508, -0.001101, -0.002724, -0.00226, -0.001955, -0.003835, 0.005333, 0.04066, -0.1272, 0.2383 }, 0.1684, 1.314, 0.02877, 3.3e+05, 19.77, 46.73, 32.77, 1.334, { 4.093e-05, 1.696e-05, 3.7e-05, 2.007e-05, 5.173e-05, 7.9e-06, 1.548e-05, 1.318e-05, 4.918e-05, -9.317e-06, 4.588e-06, 6.379e-06, 5.325e-05, -1.113e-05, 4.907e-06, 2.88e-06, 7.37e-05, -2.965e-05, -1.799e-05, -2.011e-05, 7.225e-05, -9.229e-05, -0.000106, -6.441e-05, -0.0001877, -0.0001087, -0.0001312, -0.0001392, -1.592e-05, -0.0005205, -0.0004709, -0.000784, -0.001281, -0.0002927, -0.0007898, -0.0007053, -0.0005649, -0.001501, -0.001136, -0.001817, -0.002943, -0.003982, -0.005783, -0.007174, -0.007655, -0.008387, -0.008454, -0.008542, -0.009554, -0.009243, 0.003194, -0.005154, -0.004508, -0.01632, -0.02062, -0.03015, 0.0004346, 0.01727, -0.03184, -0.01467, 0.003711, -0.008961, 0.06049, 0.0226, 0.01647, -0.2212, -0.287, 0.02729, -0.4928, -0.7062, -0.2755, -0.721, -0.5473, -0.5314, -0.687, -0.6203, -0.3897, -0.1665, -0.1046, 0.2069, -1.176, -0.07727, 0.09751, -0.7024, 0.4423, -0.381, 0.1085, -0.5553, -0.5553, -0.5553, -0.5553, -0.5553, -0.5553, -0.5553, -0.5553, -0.5553 }, { -2.12e-05, -1.978e-06, -2.635e-05, 6.817e-06, -1.957e-05, -5.464e-06, -5.35e-05, 1.414e-05, 5.53e-07, -1.383e-05, -7.98e-05, -6.066e-07, -1.064e-05, -2.664e-05, -0.0001119, 1.632e-05, 2.096e-06, 7.013e-06, -9.292e-05, 7.579e-05, 8.331e-05, 8.202e-05, -3.914e-05, 0.0001104, 0.0001267, 7.532e-05, 0.0002583, 5.691e-05, -2.337e-05, -1.079e-05, 0.0001209, -0.0003277, -0.0002037, -0.0004963, -0.0008824, -0.0007024, -0.0006291, -0.001627, -0.00154, -0.001902, -0.00292, -0.003976, -0.005723, -0.006337, -0.008138, -0.01126, -0.01126, -0.01476, -0.01352, -0.01797, -0.02017, -0.03255, -0.0141, -0.01489, -0.03164, -0.006648, -0.0128, -0.00425, -0.0008317, -0.2063, -0.592, -0.1458, -0.3466, 0.7416, 0.2639, 0.5289, 0.3211, 0.5699, 1.59, 1.534, 0.9093, 0.2015, 0.09163, -0.01823, -0.1281, -0.1067, -0.08538, -0.06403, -0.04269, -0.02134, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, 1.018, 3.071, 2.496, 0.3305, 1.078, 23.14 },
            twoStageCharacter ("Raw", { 26, 0.69, 63, 2.1, 0.135, 8716, 0.7, 0.42, 3.03, 1.32, 15.9, 1.85 }, rawStages, { 1.002, 5.269, 1.565, 0.0625, 1.675, 20 }),
        }};
        return table;
    }

    struct Settings
    {
        double drive = 5.0;          // 0..10
        int character = 0;           // index into characters()
        bool hot = false;
        double tiltDb = 0.0;         // -12..12, dark .. bright
        double lowCutHz = 20.0;      // 20..1000
        bool lowBump = false;        // resonance at the low cut
        double highCutHz = 20000.0;  // 1000..20000 (20000 = off)
        bool steep = false;
        double blend = 100.0;        // 0..100 %
        double outputDb = 0.0;       // -24..12, wet signal only
        bool autoLevel = true;
    };

    // Shared numbers of the filters (fitted like the characters)
    struct Tuning
    {
        double lowCutScale = 1.0046, lowCutQ = 0.85446, bumpQ = 1.5288;
        double tiltDarkShelfHz = 960.66, tiltDarkDbPerDb = -1.9998, tiltDarkGainPerDb = 0.41943, tiltDarkQ = 0.34295;
        double tiltBrightShelfHz = 264.39, tiltBrightDbPerDb = 1.9548, tiltBrightGainPerDb = 0.40005, tiltBrightQ = 0.3471;
        double dcBlockHz = 5.0;
        // blend law: wet share at 0, 25, 50, 75, 100 %
        std::array<double, 5> blendWet { 0.0, 0.1129, 0.2798, 0.5358, 1.0 };
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    // High cut after the shaper, one row per eighth of the knob (1 kHz,
    // 1.45 kHz .. 20 kHz). Fitted to the measured response at each setting,
    // smooth from row to row so that settings in between stay in shape.
    // Soft: pass band gain dB, pole f/setting, pole Q, zero f/setting, zero Q
    inline std::array<std::array<double, 5>, 9>& gentleRows()
    {
        static std::array<std::array<double, 5>, 9> rows { {
            { -0.96379, 1.8541, 0.58477, 10.996, 0.27094 },
            { -0.29173, 1.5547, 0.58967, 8.0957, 0.27776 },
            { -0.025921, 1.3393, 0.6139, 5.822, 0.29462 },
            { -0.002048, 1.2142, 0.6468, 4.1431, 0.3412 },
            { -0.017326, 1.2004, 0.68671, 3.0095, 0.45965 },
            { -0.012414, 1.2849, 0.77693, 2.1975, 0.74714 },
            { -0.0073273, 1.3578, 1.1558, 1.6042, 1.4959 },
            { -0.0044721, 1.3347, 1.9866, 1.4114, 2.9684 },
            { -0.0014099, 1.2904, 3.4802, 1.3136, 5.8516 },
        } };
        return rows;
    }

    // Steep: pass band gain dB, two low passes (f/setting, Q each), then
    // poles and zeros (pole f/setting, pole Q, zero f/setting, zero Q)
    inline std::array<std::array<double, 9>, 9>& steepRows()
    {
        static std::array<std::array<double, 9>, 9> rows { {
            { -2.5797, 2.9479, 1.4527, 2, 0.83507, 1.3988, 0.53704, 4.4081, 15.943 },
            { -0.88466, 2.2796, 1.3736, 1.6422, 0.81736, 1.1616, 0.54179, 3.6012, 6.7748 },
            { -0.080691, 1.884, 1.3284, 1.3318, 0.84459, 1.08, 0.54782, 3.1444, 2.878 },
            { 0.033944, 1.5039, 1.4347, 1.0843, 0.86766, 1.0946, 0.54339, 2.6156, 1.2292 },
            { -0.00054188, 1.2308, 1.5945, 0.92299, 0.88611, 1.1148, 0.46716, 2.4872, 0.58013 },
            { 0.011715, 1.091, 1.8098, 0.84146, 0.79474, 1.1429, 0.39126, 2.5829, 0.31494 },
            { 0.00779, 1.0325, 2.028, 0.76712, 0.67994, 1.1888, 0.33211, 2.7546, 0.17991 },
            { 0.00086228, 1.0126, 2.1978, 0.7196, 0.64111, 1.1993, 0.27196, 2.9684, 0.10626 },
            { 0.0023402, 0.95118, 2.2192, 0.67584, 0.63743, 1.2368, 0.22801, 3.0719, 0.061818 },
        } };
        return rows;
    }

    // 4x oversampling: windowed-sinc FIR, 61 taps (centre 30) padded to 64;
    // up + down = 60 samples at 4x = 15 samples latency at the base rate
    // (the output is taken at the first 4x phase of each input sample)
    struct Oversampler
    {
        static constexpr int os = 4, taps = 64, phaseTaps = taps / os, latency = 15;
        std::array<double, taps> fir {};

        Oversampler()
        {
            double sum = 0.0;

            for (int i = 0; i < 61; ++i)
            {
                const double n = i - 30.0, x = n / os;
                const double sinc = std::abs (x) < 1e-12 ? 1.0 : std::sin (pi * x * 0.95) / (pi * x * 0.95);
                const double r = 2.0 * i / 60.0 - 1.0;
                const double kaiser = besselI0 (8.0 * std::sqrt (std::max (0.0, 1.0 - r * r))) / besselI0 (8.0);
                fir[(size_t) i] = sinc * kaiser;
                sum += fir[(size_t) i];
            }

            for (auto& f : fir)
                f *= os / sum;
        }

        static double besselI0 (double x)
        {
            double s = 1.0, t = 1.0;

            for (int k = 1; k < 30; ++k)
            {
                t *= (x / (2.0 * k)) * (x / (2.0 * k));
                s += t;
            }

            return s;
        }
    };

    class Processor
    {
    public:
        void prepare (double sampleRate, int numChannels)
        {
            rate = sampleRate;
            channels.assign ((size_t) std::max (1, numChannels), Channel());
            configured = false;
        }

        void reset()
        {
            for (auto& c : channels)
                c = Channel();
        }

        // Latency the host should compensate (samples): the wet path stays
        // one sample behind the dry path
        static int latencySamples()            { return Oversampler::latency - 1; }

        void setSettings (const Settings& s)
        {
            if (configured && s.character == settings.character && s.tiltDb == settings.tiltDb && s.lowCutHz == settings.lowCutHz
                && s.lowBump == settings.lowBump && s.highCutHz == settings.highCutHz && s.steep == settings.steep)
            {
                settings = s;
                return;
            }

            settings = s;
            configured = true;
            const auto& ch = characters()[(size_t) std::clamp (s.character, 0, (int) characters().size() - 1)];
            const auto& t = tuning();
            using K = Biquad::Kind;
            pre.clear();
            // the low cut (above its lowest setting) takes over the high pass of
            // the character when it is higher
            const double lowCut = s.lowCutHz * t.lowCutScale;

            if (s.lowCutHz > 20.5 && lowCut > ch.eqHpHz)
                pre.push_back (Biquad::make (K::highPass, rate, lowCut, s.lowBump ? t.bumpQ : t.lowCutQ));
            else
                pre.push_back (Biquad::make (K::highPass, rate, ch.eqHpHz, s.lowBump ? t.bumpQ : ch.eqHpQ));

            if (ch.eqPeakDb != 0.0)
                pre.push_back (Biquad::make (K::peak, rate, ch.eqPeakHz, ch.eqPeakQ, ch.eqPeakDb));

            if (ch.eqShelfDb != 0.0)
                pre.push_back (Biquad::make (K::highShelf, rate, ch.eqShelfHz, 0.7, ch.eqShelfDb));

            tiltGain = 1.0;

            if (s.tiltDb < 0)
            {
                pre.push_back (Biquad::make (K::highShelf, rate, t.tiltDarkShelfHz, t.tiltDarkQ, -t.tiltDarkDbPerDb * s.tiltDb));
                tiltGain = std::pow (10.0, -t.tiltDarkGainPerDb * s.tiltDb / 20.0);
            }
            else if (s.tiltDb > 0)
            {
                pre.push_back (Biquad::make (K::lowShelf, rate, t.tiltBrightShelfHz, t.tiltBrightQ, -t.tiltBrightDbPerDb * s.tiltDb));
                tiltGain = std::pow (10.0, t.tiltBrightGainPerDb * s.tiltDb / 20.0);
            }

            const double osRate = rate * Oversampler::os;
            post.clear();

            if (s.steep || s.highCutHz < 19999.0)
            {
                // high cut: per setting a table row, interpolated between the
                // nine rows (one per eighth of the knob, 1 kHz .. 20 kHz on a
                // log scale); frequencies relative to the setting. Low settings
                // also lower the pass band (gain of the row).
                const double pos = std::clamp (std::log (s.highCutHz / 1000.0) / std::log (20.0), 0.0, 1.0) * 8.0;
                const size_t i = std::min ((size_t) pos, (size_t) 7);
                const double u = pos - (double) i;
                const double hc = s.highCutHz;

                if (s.steep)
                {
                    const auto& r0 = steepRows()[i]; const auto& r1 = steepRows()[i + 1];
                    std::array<double, 9> r {};
                    r[0] = r0[0] + u * (r1[0] - r0[0]);
                    for (size_t k = 1; k < r.size(); ++k)
                        r[k] = r0[k] * std::pow (r1[k] / r0[k], u);
                    post.push_back (Biquad::make (K::lowPass, osRate, hc * r[1], r[2]).scaled (std::pow (10.0, r[0] / 20.0)));
                    post.push_back (Biquad::make (K::lowPass, osRate, hc * r[3], r[4]));
                    post.push_back (Biquad::makePoleZero (osRate, hc * r[5], r[6], hc * r[7], r[8]));
                }
                else
                {
                    const auto& r0 = gentleRows()[i]; const auto& r1 = gentleRows()[i + 1];
                    std::array<double, 5> r {};
                    r[0] = r0[0] + u * (r1[0] - r0[0]);
                    for (size_t k = 1; k < r.size(); ++k)
                        r[k] = r0[k] * std::pow (r1[k] / r0[k], u);
                    post.push_back (Biquad::makePoleZero (osRate, hc * r[1], r[2], hc * r[3], r[4]).scaled (std::pow (10.0, r[0] / 20.0)));
                }
            }

            dcBlock = Biquad::make (K::highPass, rate, t.dcBlockHz, 0.5);
        }

        // In place, one channel after the other is fine: no shared state
        void process (float* const* data, int numChannels, int numSamples)
        {
            auto ch = characters()[(size_t) std::clamp (settings.character, 0, (int) characters().size() - 1)];
            const double leak = settings.hot ? ch.hotLeak : 0.0;

            if (settings.hot)
            {
                ch.followBias *= ch.hotFollow;
                ch.followSag *= ch.hotFollow;
                ch.sharpPos *= ch.hotSharp;
                ch.sharpNeg *= ch.hotSharp;
            }

            const auto& t = tuning();
            const double drive = std::clamp (settings.drive, 0.0, 10.0);
            const double preGain = tiltGain * dbToGain (ch.preDb + ch.preDbPerDrive * drive + (settings.hot ? ch.hotDb : 0.0));
            // the same level at drive 0 with and without "Auto"; "Auto" takes back the gain per drive step
            double postDbTotal = ch.postDb + 13.2;

            if (settings.autoLevel)
                postDbTotal += -ch.matchDbPerDrive * drive + (settings.hot ? ch.hotMatchDb : 0.0);

            const double postGain = dbToGain (postDbTotal);
            const double outGain = dbToGain (settings.outputDb);
            const double wet = blendWet (settings.blend), dry = 1.0 - wet;
            const double osRate = rate * Oversampler::os;
            const double att = 1.0 - std::exp (-1.0 / (std::max (0.01, ch.attackMs) * 0.001 * osRate));
            const double rel = 1.0 - std::exp (-1.0 / (std::max (0.01, ch.releaseMs) * 0.001 * osRate));
            const double fbAtt = 1.0 - std::exp (-1.0 / (std::max (0.01, ch.fbAttackMs) * 0.001 * osRate));
            const double fbRel = 1.0 - std::exp (-1.0 / (std::max (0.01, ch.fbReleaseMs) * 0.001 * osRate));
            const double fbFollow = ch.fbGainMs > 0.0 ? 1.0 - std::exp (-1.0 / (ch.fbGainMs * 0.001 * osRate)) : 1.0;
            const double blkAtt = 1.0 - std::exp (-1.0 / (std::max (0.01, ch.blkAttackMs) * 0.001 * osRate));
            const double blkRel = 1.0 - std::exp (-1.0 / (std::max (0.01, ch.blkReleaseMs) * 0.001 * osRate));
            const TwoStage* two = ch.twoStage;
            const double slowW = two != nullptr ? 2.0 * pi * two->slowHz / osRate : 0.0;
            const double twoAtt = two != nullptr ? 1.0 - std::exp (-1.0 / (two->attackMs * 0.001 * osRate)) : 0.0;
            const double twoRel = two != nullptr ? 1.0 - std::exp (-1.0 / (two->releaseMs * 0.001 * osRate)) : 0.0;
            const double twoRest = two != nullptr ? TwoStage::curve (two->second, TwoStage::secondPerOctave, two->bias) : 0.0;
            const double twoHp = two != nullptr ? 1.0 - std::exp (-2.0 * pi * two->highPassHz / rate) : 0.0;
            const double rest = ch.bias + evenTerm (ch, ch.bias), staticOut = curve (ch, rest);
            const bool hasFix = std::any_of (ch.fixNeg.begin(), ch.fixNeg.end(), [] (double v) { return v != 0.0; })
                             || std::any_of (ch.fixPos.begin(), ch.fixPos.end(), [] (double v) { return v != 0.0; });
            Warp warpPos, warpNeg;
            warpPos.set (ch.warpPos);
            warpNeg.set (ch.warpNeg);

            for (int c = 0; c < numChannels && c < (int) channels.size(); ++c)
            {
                auto& st = channels[(size_t) c];
                float* x = data[c];

                for (int i = 0; i < numSamples; ++i)
                {
                    const double in = x[i];
                    double v = in;

                    for (size_t k = 0; k < pre.size(); ++k)
                        v = st.pre[k].run (pre[k], v);

                    v *= preGain;

                    // up: four values of this input sample
                    st.upHist[(size_t) st.upPos] = v;
                    double outAcc = 0.0;

                    for (int p = 0; p < Oversampler::os; ++p)
                    {
                        double u = 0.0;

                        for (int k = 0; k < Oversampler::phaseTaps; ++k)
                            u += ovs.fir[(size_t) (p + k * Oversampler::os)] * st.upHist[(size_t) ((st.upPos - k + Oversampler::phaseTaps) % Oversampler::phaseTaps)];

                        // block after a loud passage: slow peak against the
                        // peak of this half wave and the one before
                        if (ch.blkSag > 0.0)
                        {
                            const double a = std::abs (u);

                            if ((u >= 0.0) != st.blkSign)
                            {
                                st.blkSign = u >= 0.0;
                                st.blkPrev = st.blkCur;
                                st.blkCur = 0.0;
                            }

                            st.blkCur = std::max (st.blkCur, a);
                            st.blkEnv += (a > st.blkEnv ? blkAtt : blkRel) * (a - st.blkEnv);
                            const double excess = st.blkEnv - ch.blkRatio * std::max (st.blkCur, st.blkPrev) - ch.blkKnee;

                            if (excess > 0.0)
                                u /= 1.0 + ch.blkSag * std::pow (excess, ch.blkPow);
                        }

                        double y = 0.0;

                        if (two != nullptr)
                        {
                            const double level = std::abs (u) * (1.0 + (u >= 0 ? two->followSide : -two->followSide));
                            st.env += (level > st.env ? twoAtt : twoRel) * (level - st.env);
                            const double z = TwoStage::curve (two->first, TwoStage::firstPerOctave, u);
                            st.slowBand += slowW * (z - st.slowLow - 2.0 * two->slowDamp * st.slowBand);
                            st.slowLow += slowW * st.slowBand;
                            const double v = z + two->bias + two->slowLow * st.slowLow + two->slowBand * 2.0 * two->slowDamp * st.slowBand
                                           + (two->followBias != 0.0 ? two->followBias * std::pow (std::max (0.0, st.env), two->followPow) : 0.0);
                            y = TwoStage::curve (two->second, TwoStage::secondPerOctave, v) - twoRest;
                        }
                        else
                        {
                            // gain of the feedback loop, set by the output level so far
                            u *= st.fbGain;

                            // level follower on the shaper input
                            const double level = std::abs (u);
                            st.env += (level > st.env ? att : rel) * (level - st.env);
                            const double uw = u >= 0 ? warpPos (u) : -warpNeg (-u);
                            const double b = uw + ch.bias + ch.followBias * st.env;

                            const double arg = b + evenTerm (ch, b), off = arg - rest;
                            const double fix = hasFix ? (off >= 0 ? fixAt (ch.fixPos, off) : fixAt (ch.fixNeg, -off)) : 0.0;
                            const double y0 = curve (ch, arg) - staticOut + leak * uw;
                            y = (y0 + fix) / (1.0 + ch.followSag * st.env);

                            if (ch.fbSag > 0.0)
                            {
                                const double out = std::abs (y0);
                                st.fbEnv += (out > st.fbEnv ? fbAtt : fbRel) * (out - st.fbEnv);
                                st.fbGain += fbFollow * (1.0 / (1.0 + ch.fbSag * std::max (0.0, st.fbEnv - ch.fbKnee)) - st.fbGain);
                            }
                        }

                        for (size_t k = 0; k < post.size(); ++k)
                            y = st.post[k].run (post[k], y);

                        st.downHist[(size_t) st.downPos] = y;
                        st.downPos = (st.downPos + 1) % Oversampler::taps;

                        if (p == 0)
                            for (int k = 0; k < Oversampler::taps; ++k)
                                outAcc += ovs.fir[(size_t) k] * st.downHist[(size_t) ((st.downPos - 1 - k + 2 * Oversampler::taps) % Oversampler::taps)];
                    }

                    st.upPos = (st.upPos + 1) % Oversampler::phaseTaps;
                    double w = outAcc / Oversampler::os;

                    if (two != nullptr)
                    {
                        st.hp += twoHp * (w - st.hp);
                        w = (w - st.hp) * postGain;
                    }
                    else
                        w = st.dc.run (dcBlock, w) * postGain;

                    // dry delayed to one sample before the wet path
                    st.dryLine[(size_t) st.dryPos] = in;
                    const double d = st.dryLine[(size_t) ((st.dryPos + 1) % dryLen)];
                    st.dryPos = (st.dryPos + 1) % dryLen;
                    x[i] = (float) (dry * d + wet * w * outGain);
                }
            }
        }

        static double dbToGain (double db)         { return std::pow (10.0, db / 20.0); }

        static double blendWet (double percent)
        {
            const auto& w = tuning().blendWet;
            const double p = std::clamp (percent, 0.0, 100.0) / 25.0;
            const int i = std::min (3, (int) p);
            return w[(size_t) i] + (p - i) * (w[(size_t) i + 1] - w[(size_t) i]);
        }

        // Soft clip with its own knee per side: u / (1 + |u/knee|^sharp)^(1/sharp)
        static double shape (const Character& ch, double u)
        {
            const double knee = u >= 0 ? ch.kneePos : ch.kneeNeg, sharp = u >= 0 ? ch.sharpPos : ch.sharpNeg;
            return u / std::pow (1.0 + std::pow (std::abs (u) / knee, sharp), 1.0 / sharp);
        }

        // Square term before the knee; with evenKnee it levels off, so the
        // curve stays monotonic and the clipped part turns symmetric again
        static double evenTerm (const Character& ch, double b)
        {
            const double q = ch.even * b * b;
            return ch.evenKnee > 0.0 ? q / (1.0 + (b / ch.evenKnee) * (b / ch.evenKnee)) : q;
        }

        // Shaper and the square term after it
        static double curve (const Character& ch, double u)
        {
            const double s = shape (ch, u);
            return s + ch.evenPost * s * s;
        }

        static constexpr int dryLen = Oversampler::latency;   // dry lags latency - 1

    private:
        struct Channel
        {
            std::array<BiquadState, 8> pre {}, post {};
            std::array<double, Oversampler::phaseTaps> upHist {};
            std::array<double, Oversampler::taps> downHist {};
            std::array<double, Oversampler::latency> dryLine {};
            BiquadState dc;
            int upPos = 0, downPos = 0, dryPos = 0;
            double env = 0.0, fbEnv = 0.0, fbGain = 1.0, slowLow = 0.0, slowBand = 0.0, hp = 0.0;
            double blkEnv = 0.0, blkCur = 0.0, blkPrev = 0.0;
            bool blkSign = true;
        };

        double rate = 44100.0, tiltGain = 1.0;
        Settings settings;
        bool configured = false;
        std::vector<Biquad> pre, post;
        Biquad dcBlock;
        Oversampler ovs;
        std::vector<Channel> channels;
    };
}
