#pragma once

// Signal path of the built-in "Saturator" without engine or JUCE
// dependencies (the plugin in Saturator.cpp wraps it; an offline harness
// can run it on raw samples).
//
//   in -> character EQ -> tilt -> low cut -> drive gain -> 4x up
//      -> ringing sag -> gain of the feedback loop -> input curve per side (points of its
//      slope) -> shaper with a level follower (bias + sag), a square term
//      before the knee that levels off and one after the knee, plus a fine
//      correction table around the operating point -> high cut -> 4x down
//      -> DC block -> output gain (level match per drive) -> blend with dry
//      -> output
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
// A second sag before the shaper rings: its level passes a resonant low
// pass, so some time after a level drop the gain dips once more (per
// character; off when rsSag is 0).
//
// The wet path is one sample later than the dry path (the 4x filters are
// compensated for the dry signal up to that sample); the plugin reports
// the rest as latency.
//
// Every number of a character lives in one table (Character); they were
// fitted to measurements of the tone shapes it should have.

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
        // sag that rings: the level at the shaper input through a resonant
        // low pass (rsHz, damping rsDamp) sets a gain before the shaper,
        // 1 / (1 + rsSag * value above rsKnee); after a level drop the value
        // swings below and then above its new level, so the gain dips a
        // while later (0 = off)
        double rsSag = 0.0, rsHz = 2.0, rsDamp = 0.3, rsKnee = 0.0;
        // fine correction of the shaper curve, per side: values added to the
        // curve at the distances fixLevel (k) from the operating point at rest,
        // linear in between, constant beyond the last point (all 0 = off). It
        // carries the structure of the harmonics over level that the smooth
        // curve cannot follow (notches and jumps); the detector of the
        // feedback loop sees the smooth curve only
        std::array<double, 96> fixNeg {}, fixPos {};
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

    // Fitted characters (see the comment at the top). Order = index of the
    // "Character" parameter.
    inline std::array<Character, 5>& characters()
    {
        static std::array<Character, 5> table {{
            // name, eqHpHz, eqHpQ, eqPeakHz, eqPeakDb, eqPeakQ, eqShelfHz, eqShelfDb, preDb, preDbPerDrive, postDb,
            // matchDbPerDrive, kneePos, sharpPos, kneeNeg, sharpNeg, bias, even, evenPost, followBias, followSag,
            // attackMs, releaseMs, hotDb, hotMatchDb, evenKnee, { warpPos }, { warpNeg }, hotFollow, hotSharp, hotLeak,
            // fbSag, fbAttackMs, fbReleaseMs, fbGainMs, fbKnee, rsSag, rsHz, rsDamp, rsKnee, { fixNeg }, { fixPos }
            { "Smooth", 22.97, 0.6936, 458.8, -0.1004, 0.2, 1.42e+04, 0.8488, -1.999, 3.296, -12.75, 1.586, 1, 31.56, 0.6553, 2.45, 0.04869, -0.2389, -0.09297, 0.07243, 0.002494, 0.05199, 52.92, 17.15, -2.833, 3.883, { -0.002051, -0.001099, -0.0001831, 0, -0.002344, 0.002344, 0.002344, -0.009961, -0.04805, 0.6967, -0.15 }, { -0.004834, 1.831e-05, 0, -0.0008789, 0.0005859, 0.000293, -0.001465, 0.0005859, 0.1406, -3.998, 0.8273 }, 0.7386, 1.509, 0.0008434, 0, 10, 100, 0, 0, 0, 2, 0.3, 0, { 4.388e-06, 3.487e-06, 7.871e-06, 3.393e-06, 1.394e-05, 5.065e-06, 1.28e-05, -2.168e-06, -4.742e-06, 2.741e-06, -1.411e-05, -5.142e-07, -1.321e-05, -1.391e-05, -7.247e-06, -1.743e-05, -1.98e-05, -2.519e-05, -2.021e-05, -3.855e-05, -4.319e-05, -4.788e-05, -7.182e-05, -7.06e-05, -9.046e-05, -9.677e-05, -0.0001174, -9.072e-05, -6.962e-05, -3.345e-05, -1.361e-05, 8.434e-06, 5.025e-05, 4.05e-05, -1.264e-05, -0.0001075, -5.052e-05, 0.0001545, 0.0002908, 0.000188, 0.0007582, 0.0001022, 0.0003636, -0.0006001, 4.047e-05, -0.0004843, -0.0006944, -0.002192, -0.000748, -0.0006452, -0.0006037, 4.016e-05, 0.000383, -0.003607, -0.00632, 0.0021, 0.001401, 0.02131, 0.02031, 0.04693, 0.001715, -0.005518, -0.01054, -0.002657, -0.01949, -0.006241, -0.003377, 0.007469, 0.0217, -0.005584, -0.003548, 0.02074, 0.005985, 0.03784, 0.009828, 0.032, -0.00971, 0.003717, 0.0231, 0.06161, 0.05255, 0.04271, -0.005961, -0.01144, -0.02394, 0.02186, -0.1274, 0.04663, 0.03979, 0.1573, 0.06439, -0.08909, 0.03672, -0.05414, -0.05414, -0.05414 }, { -2.989e-06, -1.403e-05, -7.875e-06, -6.758e-06, -6.546e-06, -2.799e-06, -8.247e-07, 1.674e-07, -9.13e-06, -4.338e-06, -3.025e-07, 1.433e-06, 2.589e-06, 3.18e-06, 3.165e-06, 1.27e-05, 1.7e-05, 2.35e-05, 3.429e-05, 5.663e-05, 7.347e-05, 8.681e-05, 0.0001196, 0.0001282, 0.0001573, 0.0001702, 0.0001739, 0.0001465, 0.0001485, 0.0001345, 0.0001161, 0.0001188, 0.0001091, 0.0001299, 0.0001451, 0.0001715, 0.0001757, 0.000176, 0.0003096, 0.0002772, 0.0003356, -6.372e-06, -0.000227, -0.000284, -0.0003713, 0.0008735, -0.0005887, 0.0002227, -0.002631, -0.004916, -0.006898, -0.01281, -0.01143, -0.01508, -0.005159, -0.006671, 0.002646, 0.009547, 0.03763, 0.03356, -0.0105, -0.03809, -0.006107, -0.0148, -0.01557, 0.01036, -0.01685, 0.03128, 0.03355, 0.07921, 0.02909, 0.03435, -0.051, 0.01873, 0.1124, -0.04945, -0.03246, -0.02486, -0.1547, 0.1367, 0.007838, -0.001903, 0.1149, -0.03183, 0.1274, 0.06482, 0.03487, -0.1247, 0.03565, 0.02376, -0.02593, 0.06124, -0.03701, 0.1292, 0.1292, 0.1292 } },
            { "Bright", 11.78, 0.4772, 914.1, -0.4242, 0.2, 1.115e+04, 3.212, 1.355, 3.301, -14.65, 1.245, 1, 9.458, 0.7768, 55.5, 0.06795, -0.004533, 0.1225, 0.3121, 0.1125, 23.9, 150.5, 19.26, -2.151, 0, { -0.004102, -0.0003906, -0.0007813, 0, 0.0009767, 0.001563, -0.001367, 0.004687, 0.007032, 2.984, 0.1 }, { 0.002344, 0, 0, -0.0007813, 0.001367, -0.004297, 0.002734, 0.02656, -0.002344, -0.01797, -0.00469 }, 0.514, 1.778, 0.002975, 0.007614, 0.008866, 114, 5.196, 0.1051, 0, 2, 0.3, 0, { -0.0001335, -0.0001165, -0.0001687, -0.000183, -8.415e-05, -0.0001835, -0.0001919, -0.0002043, -0.0001715, -0.0002721, -0.0002194, -0.0002619, -0.0001842, -0.00027, -0.0002773, -0.000286, -0.0003096, -0.0003288, -0.0003065, -0.0003651, -0.0004078, -0.0003672, -0.0004385, -0.0004922, -0.0005497, -0.0005463, -0.0005029, -0.0006795, -0.0006126, -0.0005224, -0.0006259, -0.0006953, -0.001058, -0.00108, -0.001286, -0.001305, -0.001072, -0.001734, -0.001565, -0.001201, -0.0007951, -0.003182, -0.001821, -0.003717, -0.003411, -0.002813, -0.005656, -0.002982, 0.001171, 0.01024, 0.008927, 0.01105, 0.03561, 0.02151, 0.04602, 0.06016, 0.03056, 0.04473, 0.05196, 0.07888, 0.1449, 0.02946, 0.02918, -0.00804, -0.08584, -0.4807, -0.0257, -0.0898, -0.06684, -0.7253, -0.2245, 0.175, -0.249, 0.05992, -0.4925, -0.3576, -0.7202, -0.5362, 0.3643, 0.07785, 0.0106, 0.8152, -0.9929, 0.423, -0.4473, -0.5602, -0.07136, -0.2521, -0.3218, 0.9982, 0.6803, -1.261, 0.04444, 0.4767, 0.4767, 0.4767 }, { 0.0001782, 0.000186, 0.0001936, 0.0001916, 0.0002356, 0.0002521, 0.0002437, 0.0002838, 0.0003094, 0.000334, 0.000323, 0.0003584, 0.000387, 0.0004265, 0.0003976, 0.0005105, 0.0004855, 0.0005423, 0.0005409, 0.0005881, 0.0006305, 0.0006739, 0.0007137, 0.0007848, 0.0007914, 0.0008476, 0.0009497, 0.0009328, 0.000997, 0.001055, 0.001136, 0.001218, 0.001168, 0.001377, 0.001445, 0.001385, 0.001413, 0.001423, 0.001446, 0.002064, 0.001902, 0.002084, 0.002824, 0.002696, 0.002938, 0.003413, 0.003406, 0.004262, 0.003654, 0.006367, 0.002469, 0.006229, -0.001164, 0.005887, -0.006584, 0.0075, 9.717e-05, 0.009869, 0.006726, 0.007996, 0.01778, 0.01198, -0.003014, 0.03604, -0.001746, 0.02476, -0.008208, 0.01104, 0.009397, 0.01236, -0.01461, -0.01356, -0.01314, 0.002869, -0.01055, -0.02976, -0.05157, -0.09596, -0.07159, -0.01742, -0.139, -0.1355, -0.09795, -0.1844, -0.1427, -0.1707, -0.2137, -0.2716, -0.2893, -0.2578, -0.3702, 0.1467, 0.01172, 0.03763, 0.03763, 0.03763 } },
            { "Round", 23.94, 0.8539, 452.7, 1.052, 0.2714, 1.174e+04, -2.017, 6.509, 3.066, -21.55, 1.43, 1, 3.68, 2.184, 1.441, 0.215, -0.02393, 0.008705, 0.1919, 0.03713, 569.2, 546.8, 18.88, -0.631, 0.4969, { -0.008679, 0.0001465, -0.000293, 0.0001419, 0.0001465, -0.009961, 0.03809, -0.004651, 0.07383, 0.5818, -0.225 }, { -0.009155, 0.005786, 0.0005951, 7.324e-05, 0, 0.0007324, -0.01172, 0.01992, -0.00293, -0.1137, 0.791 }, 0.7395, 0.8502, 0.0006888, 0, 10, 100, 0, 0, 0.005695, 2.307, 0.03211, 34.97, { 0.0001665, 0.0001988, 0.0002007, 0.0002107, 0.0002282, 0.000237, 0.0002839, 0.0002652, 0.0002921, 0.0003134, 0.0003347, 0.0003449, 0.0003728, 0.0003934, 0.000416, 0.0004457, 0.0004963, 0.000513, 0.0005585, 0.0006013, 0.0006666, 0.000682, 0.0007954, 0.0008168, 0.0009425, 0.0009409, 0.001084, 0.00103, 0.0008093, 0.00105, 0.0009099, 0.001117, 0.001389, 0.001581, 0.001518, 0.001683, 0.00251, 0.001524, 0.002261, 0.001245, 0.001291, 0.0007707, 0.001064, 0.002156, 0.001886, 0.0003964, -0.0009238, -0.003397, -0.002148, -0.008156, -0.007878, -0.01326, -0.0159, -0.02038, -0.02894, -0.03138, -0.03703, -0.04106, -0.04051, -0.04912, -0.03937, -0.09018, -0.04014, -0.05237, -0.0823, -0.09664, -0.08759, -0.1486, -0.1637, -0.09008, -0.05936, -0.2098, -0.1108, -0.1579, -0.1699, -0.2355, -0.346, -0.3531, -0.4574, -0.4628, -0.4033, -0.2532, -0.3306, -0.1233, -0.3035, -0.1815, -0.2238, -0.5004, 0.5036, -0.08239, 0.6075, -0.1766, 0.4586, -0.3627, -0.3627, -0.3627 }, { -0.000141, -0.0001134, -0.0001966, -0.0001489, -0.00019, -0.0002038, -0.0002235, -0.0002565, -0.0002712, -0.0002885, -0.0003183, -0.0003436, -0.0003784, -0.000398, -0.0004339, -0.0004515, -0.0004885, -0.0005302, -0.0005495, -0.0006117, -0.000643, -0.0007225, -0.000737, -0.0008154, -0.000824, -0.0009135, -0.0008963, -0.0008946, -0.0008529, -0.000976, -0.001045, -0.0007814, -0.001073, -0.0009092, -0.001193, -0.0006346, -0.001808, -0.0004421, -0.001798, -0.001323, -0.002013, -0.001731, -0.001716, -0.001482, -0.001031, 0.0004666, -0.0007022, -0.0004151, -0.0007199, 0.001661, 0.005738, 0.00678, 0.008662, 0.009225, 0.01109, 0.01577, 0.01648, 0.01554, 0.01744, 0.0167, 0.0167, 0.01445, 0.01306, 0.007194, -0.002291, -0.02164, -0.05009, -0.07036, -0.118, -0.1825, -0.2996, -0.463, -0.5862, -0.5464, -0.4954, -0.1727, -0.1414, -0.3638, -0.2159, -0.4368, -0.4388, 0.1206, 0.109, -0.6667, -0.2071, -0.3352, -1.149, 0.3282, -0.01042, -0.8969, -0.0368, -0.2932, -0.3271, 0.293, 0.293, 0.293 } },
            { "Thick", 24.65, 0.5139, 1503, -1.456, 0.2, 1.165e+04, 1.577, 3.628, 2.405, -14.41, 1.108, 1, 6.386, 0.9499, 2.758, 0.4361, -0.3406, 0.02883, 0.087, 0.2161, 0.9621, 51.43, 18.21, -3.914, 0.1146, { -0.00769, -0.002417, 0.007581, 0.0104, 0.02024, 0.03413, -0.001758, -0.07148, 0.3164, -3.98, -2.653 }, { -0.00769, 0.0002975, -0.0003296, -0.003516, -0.002197, -0.001172, -0.004395, -0.000293, 0.0375, -0.1232, 0.2382 }, 0.1572, 1.342, 0.02837, 3902, 19.77, 46.73, 14.54, 1.355, 0, 2, 0.3, 0, { 4.093e-05, 1.696e-05, 3.7e-05, 2.007e-05, 5.173e-05, 7.9e-06, 1.548e-05, 1.318e-05, 4.918e-05, -1.5e-05, -6.778e-06, -1.067e-05, 3.052e-05, -3.954e-05, -2.919e-05, -3.69e-05, 2.824e-05, -7.61e-05, -6.543e-05, -6.854e-05, 2.283e-05, -0.0001427, -0.0001574, -0.0001168, -0.0002411, -0.0001519, -0.0001643, -0.0001622, -2.874e-05, -0.0005232, -0.0004634, -0.0007664, -0.001253, -0.0003137, -0.0008595, -0.0008237, -0.000732, -0.001717, -0.001401, -0.00213, -0.003305, -0.004416, -0.006288, -0.007751, -0.008304, -0.009108, -0.009247, -0.009406, -0.01049, -0.009562, 0.003492, -0.00424, -0.002977, -0.01417, -0.01786, -0.02677, 0.004433, 0.0193, -0.03178, -0.01657, -0.0001611, -0.0148, 0.05268, 0.01283, 0.004728, -0.2414, -0.3156, -0.009711, -0.5382, -0.76, -0.3378, -0.7917, -0.6264, -0.589, -0.7231, -0.6349, -0.3828, -0.1381, -0.05478, 0.2783, -1.083, 0.01155, 0.1823, -0.6216, 0.519, -0.3083, 0.1772, -0.4907, -1.699, -4.565, -2.608, -6.112, 16.88, 6.48, 6.48, 6.48 }, { -2.12e-05, -1.978e-06, -2.635e-05, 6.817e-06, -1.957e-05, -5.464e-06, -5.35e-05, 1.414e-05, 5.53e-07, -3.582e-06, -5.931e-05, 3.013e-05, 3.034e-05, 2.459e-05, -5.045e-05, 8.804e-05, 8.406e-05, 8.396e-05, -2.099e-05, 0.0001427, 0.0001452, 0.0001389, 1.272e-05, 0.0001572, 0.0001685, 0.0001225, 0.0003108, 0.0001148, 3.988e-05, 5.782e-05, 0.0001949, -0.0002484, -0.000119, -0.0003595, -0.0006936, -0.0004615, -0.0003361, -0.001282, -0.001143, -0.001453, -0.002419, -0.003347, -0.004967, -0.005453, -0.007127, -0.01012, -0.009998, -0.01337, -0.012, -0.0158, -0.01736, -0.0291, -0.01, -0.01015, -0.02625, -0.0006186, -0.006128, 0.002432, 0.005859, -0.1996, -0.5853, -0.1391, -0.3399, 0.7483, 0.2706, 0.5561, 0.3688, 0.6381, 1.679, 1.643, 1.039, 0.3517, 202.9, -2002, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
            { "Raw", 28.38, 0.5028, 104.2, 2.001, 0.2461, 8716, 0.8118, 1.817, 3.072, -16.85, 1.301, 1, 3.887, 1.206, 34.1, 0.7286, -0.00517, 0.7305, 0.108, 0.1594, 14.93, 27.62, 15.96, 0.08527, 0, { -0.01172, 0.000769, -0.01091, 0.007068, 0.01245, 0.007617, -0.00293, -0.01934, -0.08593, 2.226, -0.675 }, { 0.003223, 0.001135, 0.0005859, 0.003516, -0.004321, -0.0126, -0.001172, 0.007031, -0.05117, 0.003369, 0.02988 }, 0.4756, 1.328, 0.01129, 0, 10, 100, 0, 0, 0, 2, 0.3, 0, { 9.313e-05, 7.941e-05, 8.19e-05, 9.472e-05, 8.635e-05, 6.602e-05, 9.02e-05, 3.069e-05, 6.285e-05, 1.773e-05, 0.0001141, 0.0001303, 8.71e-05, 0.0001334, 6.454e-05, 0.0001674, 5.105e-05, 0.0002338, 7.699e-05, 0.0002567, 0.0001043, 0.0003164, 0.0001411, 0.0003048, 0.0002611, 0.0003831, 0.0002002, 0.0004183, 0.0002696, 0.0005255, 0.0004356, 0.0003739, 0.0006811, 0.0004887, 0.0005184, 0.0007703, 0.0007695, 0.0009268, 0.00105, 0.001198, 0.0009523, 0.0004468, -0.0002557, -0.001491, -0.002595, -0.003682, -0.005063, -0.008973, -0.01434, -0.02051, -0.02751, -0.04032, -0.04358, -0.03466, -0.05256, -0.05872, -0.06233, -0.09174, -0.1375, -0.2198, -0.2401, -0.3481, -0.3841, -0.5664, -0.5671, -0.5434, -0.4212, -0.2142, -0.2355, -0.4364, -0.5483, -0.3832, -1.086, -0.194, -0.6499, -0.5949, -0.2167, -0.4962, -0.5511, -0.42, -0.9506, -0.4137, -0.9251, -0.2905, -1.167, -1.01, -0.679, -0.9853, -1.701, -1.222, -1.154, -1.691, -0.1649, -1.089, -1.089, -1.089 }, { -8.747e-05, -0.0001043, -0.0001109, -8.623e-05, -0.0001062, -7.286e-05, -0.0001566, -6.849e-05, -0.0001772, -9.9e-05, -0.0002506, -8.584e-05, -0.0001824, -0.0001838, -0.0002294, -0.0002383, -0.0001821, -0.0002823, -0.0002598, -0.000336, -0.0003316, -0.0004171, -0.0003802, -0.00045, -0.0004651, -0.0004745, -0.0005356, -0.0005518, -0.0007203, -0.0008975, -0.0009797, -0.001277, -0.00123, -0.001575, -0.001192, -0.001564, -0.001363, -0.001324, -0.001162, -0.0007471, -0.0003088, 0.0003878, 0.000558, 0.0007463, 0.0005584, 0.0006045, 0.0003697, -0.0001428, -0.001777, -0.004665, -0.007583, -0.01735, -0.0268, -0.03144, -0.04075, -0.05112, -0.05519, -0.06529, -0.07726, -0.08638, -0.07772, -0.08665, -0.1053, -0.1162, -0.1194, -0.1286, -0.1455, -0.1567, -0.1699, -0.1926, -0.2049, -0.2324, -0.2689, -0.2598, -0.2581, -0.2998, -0.3656, -0.415, -0.4646, -0.4852, -0.5536, -0.5688, -0.3383, -0.3586, -0.1703, -0.1449, 0.144, -0.4217, 0.06494, -0.7478, -0.8412, -0.7822, -1.374, -1.071, -1.071, -1.071 } },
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
        double outputDb = 0.0;       // -24..12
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
            double postDbTotal = ch.postDb;

            if (settings.autoLevel)
                postDbTotal += 13.2 - ch.matchDbPerDrive * drive + (settings.hot ? ch.hotMatchDb : 0.0);

            const double postGain = dbToGain (postDbTotal);
            const double outGain = dbToGain (settings.outputDb);
            const double wet = blendWet (settings.blend), dry = 1.0 - wet;
            const double osRate = rate * Oversampler::os;
            const double att = 1.0 - std::exp (-1.0 / (std::max (0.01, ch.attackMs) * 0.001 * osRate));
            const double rel = 1.0 - std::exp (-1.0 / (std::max (0.01, ch.releaseMs) * 0.001 * osRate));
            const double fbAtt = 1.0 - std::exp (-1.0 / (std::max (0.01, ch.fbAttackMs) * 0.001 * osRate));
            const double fbRel = 1.0 - std::exp (-1.0 / (std::max (0.01, ch.fbReleaseMs) * 0.001 * osRate));
            const double fbFollow = ch.fbGainMs > 0.0 ? 1.0 - std::exp (-1.0 / (ch.fbGainMs * 0.001 * osRate)) : 1.0;
            const double rsW = 2.0 * 3.141592653589793 * ch.rsHz / osRate;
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

                        // ringing sag, driven by the level before it
                        if (ch.rsSag > 0.0)
                        {
                            st.rsVel += rsW * (rsW * (std::abs (u) - st.rsVal) - 2.0 * ch.rsDamp * st.rsVel);
                            st.rsVal += st.rsVel;
                            u /= 1.0 + ch.rsSag * std::max (0.0, st.rsVal - ch.rsKnee);
                        }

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
                        double y = (y0 + fix) / (1.0 + ch.followSag * st.env);

                        if (ch.fbSag > 0.0)
                        {
                            const double out = std::abs (y0);
                            st.fbEnv += (out > st.fbEnv ? fbAtt : fbRel) * (out - st.fbEnv);
                            st.fbGain += fbFollow * (1.0 / (1.0 + ch.fbSag * std::max (0.0, st.fbEnv - ch.fbKnee)) - st.fbGain);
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
                    double w = st.dc.run (dcBlock, outAcc / Oversampler::os) * postGain;

                    // dry delayed to one sample before the wet path
                    st.dryLine[(size_t) st.dryPos] = in;
                    const double d = st.dryLine[(size_t) ((st.dryPos + 1) % dryLen)];
                    st.dryPos = (st.dryPos + 1) % dryLen;
                    x[i] = (float) ((dry * d + wet * w) * outGain);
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
            double env = 0.0, fbEnv = 0.0, fbGain = 1.0, rsVal = 0.0, rsVel = 0.0;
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
