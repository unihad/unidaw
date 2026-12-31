#include "DrumAnalysis.h"
#include "Progress.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <set>

namespace dawd::drums
{
    namespace
    {
        constexpr int fftOrder = 10, N = 1 << fftOrder, hop = 128;
        constexpr double edges[] = { 30, 70, 110, 160, 250, 355, 500, 710, 1000, 1400, 2000, 2800, 4000, 5600, 8000, 11300, 18000 };
        constexpr int NB = (int) std::size (edges) - 1;
        constexpr double nan = std::numeric_limits<double>::quiet_NaN();

        double centre (int b) { return std::sqrt (edges[b] * edges[b + 1]); }

        double quantile (std::vector<double> v, double q)
        {
            if (v.empty())
                return nan;

            std::sort (v.begin(), v.end());
            return v[(size_t) juce::jlimit (0, (int) v.size() - 1, (int) (q * (double) (v.size() - 1)))];
        }

        double medianOf (std::vector<double> v) { return v.empty() ? nan : quantile (v, 0.5); }

        // The audio with silence before it, without a copy (an hour: 635 MB)
        struct Padded
        {
            const std::vector<float>& audio;
            size_t silence;

            size_t size() const { return silence + audio.size(); }
            float operator[] (size_t i) const { return i < silence ? 0.0f : audio[i - silence]; }
        };

        // Power spectrum per frame (Hann, centered at t * hop), handed to
        // frame (const std::vector<float>&) one after the other: kept
        // for an hour of audio the spectra take 2.5 GB
        template <typename Fn>
        void powerFrames (const Padded& x, Fn&& frame)
        {
            juce::dsp::FFT fft (fftOrder);
            std::vector<float> win (N), buf (2 * N), p ((size_t) N / 2 + 1);

            for (int i = 0; i < N; ++i)
                win[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * i / (N - 1)));

            for (size_t c = 0; c < x.size(); c += hop)
            {
                if (c % (1024 * hop) == 0)
                    progress::at ((double) c / (double) x.size());

                std::fill (buf.begin(), buf.end(), 0.0f);

                for (int k = 0; k < N; ++k)
                {
                    auto j = (long) c - N / 2 + k;

                    if (j >= 0 && j < (long) x.size())
                        buf[(size_t) k] = x[(size_t) j] * win[(size_t) k];
                }

                fft.performFrequencyOnlyForwardTransform (buf.data());

                for (int b = 0; b <= N / 2; ++b)
                    p[(size_t) b] = buf[(size_t) b] * buf[(size_t) b];

                frame (p);
            }
        }

        // SuperFlux from 150 Hz: log magnitude, max filter over +-1 bin, rise
        // against the maximum 3-4 frames before. Takes frame after frame and
        // keeps only the maxima of the last ones; odf has one value per frame.
        struct SuperFlux
        {
            explicit SuperFlux (double rate, double lo = 150.0, double hi = 16000.0)
                : b0 (juce::jmax (1, (int) (lo / (rate / N)))), W (juce::jmin (N / 2 - 1, (int) (hi / (rate / N))) - b0 + 1),
                  L ((size_t) W + 2)
            {
                for (auto& m : M)
                    m.resize ((size_t) W);
            }

            void add (const std::vector<float>& power)
            {
                const size_t t = odf.size();
                auto& now = M[t % M.size()];

                for (int i = 0; i < W + 2; ++i)
                    L[(size_t) i] = std::log10 (1.0 + 1.0e4 * std::sqrt ((double) power[(size_t) (b0 - 1 + i)]));

                for (int i = 0; i < W; ++i)
                    now[(size_t) i] = juce::jmax (L[(size_t) i], L[(size_t) i + 1], L[(size_t) i + 2]);

                double s = 0.0;

                if (t > lag)
                {
                    const auto& a = M[(t - lag) % M.size()];
                    const auto& b = M[(t - lag - 1) % M.size()];

                    for (int i = 0; i < W; ++i)
                        s += juce::jmax (0.0, L[(size_t) i + 1] - juce::jmax (a[(size_t) i], b[(size_t) i]));
                }

                odf.push_back (s / W);
            }

            static constexpr size_t lag = 3;
            int b0, W;
            std::vector<double> L;                        // log magnitude of the frame
            std::array<std::vector<double>, lag + 2> M;   // its maxima, ring of the last frames
            std::vector<double> odf;
        };

        // Peaks with threshold = moving average (+-60 ms) + 6 % of the 90th
        // percentile, hysteresis, +-12 ms local maximum, 35 ms spacing (from
        // 15 ms a rise in the body band body does count), parabola for
        // the fine position. (frame, strength relative to P90)
        std::vector<std::pair<double, double>> peaks (const std::vector<double>& odf, double fps, const std::vector<double>* body = nullptr)
        {
            const int T = (int) odf.size();
            std::vector<double> pk;

            for (int t = 1; t + 1 < T; ++t)
                if (odf[(size_t) t] >= odf[(size_t) t - 1] && odf[(size_t) t] > odf[(size_t) t + 1])
                    pk.push_back (odf[(size_t) t]);

            const double p90 = pk.empty() ? 1.0 : juce::jmax (1.0e-12, quantile (pk, 0.9));
            double bodyP90 = 0.0;

            if (body != nullptr)
            {
                std::vector<double> bp;

                for (int t = 1; t + 1 < T; ++t)
                    if ((*body)[(size_t) t] >= (*body)[(size_t) t - 1] && (*body)[(size_t) t] > (*body)[(size_t) t + 1])
                        bp.push_back ((*body)[(size_t) t]);

                bodyP90 = bp.empty() ? 0.0 : quantile (bp, 0.9);
            }

            auto bodyAt = [&] (int f)
            {
                double v = 0.0;

                for (int d = -2; d <= 2; ++d)
                    if (f + d >= 0 && f + d < T)
                        v = juce::jmax (v, (*body)[(size_t) (f + d)]);

                return v;
            };

            const int near = (int) (0.012 * fps), gap = (int) (0.035 * fps), sep = (int) (0.015 * fps), w = (int) (0.06 * fps);
            std::vector<std::pair<double, double>> out;
            int last = -1000000;
            bool armed = true;

            for (int t = 1; t + 1 < T; ++t)
            {
                double m = 0.0;
                const int a = juce::jmax (0, t - w), b = juce::jmin (T, t + w + 1);

                for (int i = a; i < b; ++i)
                    m += odf[(size_t) i];

                m /= (double) (b - a);

                if (odf[(size_t) t] < m + 0.03 * p90)
                    armed = true;

                // Kick or snare shortly after a hat is an onset of its own,
                // even without spacing and hysteresis: in the body band (body,
                // 100 Hz - 1 kHz) it rises clearly more than at the
                // previous onset (field test 1k/1n: a hat 30 ms before the
                // kick, 25 ms before the snare swallowed it — "kick missing
                // on 1+"; in the flux from 150 Hz the hat before is louder)
                const bool follow = body != nullptr && t - last >= sep && t - last < gap
                                    && bodyAt (t) >= bodyP90 * 0.2 && bodyAt (t) >= 2.0 * bodyAt (last);

                if ((! armed && ! follow) || odf[(size_t) t] < m + 0.06 * p90)
                    continue;

                bool isMax = true;

                for (int d = -near; d <= near && isMax; ++d)
                    if (d != 0 && t + d >= 0 && t + d < T && odf[(size_t) (t + d)] > odf[(size_t) t])
                        isMax = false;

                if (! isMax || (t - last < gap && ! follow))
                    continue;

                const double y0 = odf[(size_t) t - 1], y1 = odf[(size_t) t], y2 = odf[(size_t) t + 1], den = y0 - 2.0 * y1 + y2;
                const double frac = den != 0.0 ? juce::jlimit (-0.5, 0.5, 0.5 * (y0 - y2) / den) : 0.0;
                out.push_back ({ t + frac, y1 / p90 });
                last = t;
                armed = false;
            }

            return out;
        }

        // Template as a sum of bells over log2(frequency)
        std::array<double, NB> bell (std::initializer_list<std::array<double, 3>> peaksIn)
        {
            std::array<double, NB> w {};

            for (int b = 0; b < NB; ++b)
            {
                double s = 0.02;

                for (auto& p : peaksIn)
                    s += p[2] * std::exp (-0.5 * std::pow (std::log2 (centre (b) / p[0]) / p[1], 2.0));

                w[(size_t) b] = s;
            }

            return w;
        }

        struct Event
        {
            double time = 0.0, strength = 0.0, riseDb = 0.0, hatRiseDb = 0.0;
            int frame = 0;
            std::array<double, NB> vec {};
            std::array<double, 4> lvl {}, share {};
            int bar = 0, slot = 0;
            double offMs = 0.0;
        };

        // Euclidean NMF V ~ A W with carrier masks; W is adapted from adaptFrom
        // and normalized per component
        void nmf (const std::vector<std::array<double, NB>>& V, std::array<std::array<double, NB>, 4>& W,
                  const std::array<std::array<double, NB>, 4>& masks, std::vector<std::array<double, 4>>& A, int iters, int adaptFrom)
        {
            const size_t n = V.size();
            constexpr int K = 4;
            const double eps = 1.0e-12;
            A.assign (n, { 0.1, 0.1, 0.1, 0.1 });

            for (int it = 0; it < iters; ++it)
            {
                progress::check();
                double WWt[K][K];

                for (int a = 0; a < K; ++a)
                    for (int c = 0; c < K; ++c)
                    {
                        double s = 0.0;

                        for (int b = 0; b < NB; ++b)
                            s += W[(size_t) a][(size_t) b] * W[(size_t) c][(size_t) b];

                        WWt[a][c] = s;
                    }

                for (size_t r = 0; r < n; ++r)
                {
                    double VW[K], AWW[K];

                    for (int k = 0; k < K; ++k)
                    {
                        double s = 0.0, s2 = 0.0;

                        for (int b = 0; b < NB; ++b)
                            s += V[r][(size_t) b] * W[(size_t) k][(size_t) b];

                        for (int c = 0; c < K; ++c)
                            s2 += A[r][(size_t) c] * WWt[c][k];

                        VW[k] = s;
                        AWW[k] = s2;
                    }

                    for (int k = 0; k < K; ++k)
                        A[r][(size_t) k] *= VW[k] / (AWW[k] + eps);
                }

                if (it < adaptFrom)
                    continue;

                double AtA[K][K];

                for (int a = 0; a < K; ++a)
                    for (int c = 0; c < K; ++c)
                    {
                        double s = 0.0;

                        for (size_t r = 0; r < n; ++r)
                            s += A[r][(size_t) a] * A[r][(size_t) c];

                        AtA[a][c] = s;
                    }

                for (int k = 0; k < K; ++k)
                {
                    std::array<double, NB> AtV {};

                    for (size_t r = 0; r < n; ++r)
                        for (int b = 0; b < NB; ++b)
                            AtV[(size_t) b] += A[r][(size_t) k] * V[r][(size_t) b];

                    double norm = 0.0;

                    for (int b = 0; b < NB; ++b)
                    {
                        double den = 0.0;

                        for (int c = 0; c < K; ++c)
                            den += AtA[k][c] * W[(size_t) c][(size_t) b];

                        W[(size_t) k][(size_t) b] *= AtV[(size_t) b] / (den + eps) * masks[(size_t) k][(size_t) b];
                        norm += W[(size_t) k][(size_t) b] * W[(size_t) k][(size_t) b];
                    }

                    norm = std::sqrt (norm);

                    if (norm <= 0.0)
                        norm = 1.0;

                    for (int b = 0; b < NB; ++b)
                        W[(size_t) k][(size_t) b] /= norm;

                    for (size_t r = 0; r < n; ++r)
                        A[r][(size_t) k] *= norm;
                }
            }
        }

        // Mean power spectrum (4096) at the times + off, length len
        std::vector<double> avgSpectrum (const Padded& x, double rate, const std::vector<double>& times, double off, double len)
        {
            constexpr int order = 12, nfft = 1 << order;
            const int n = juce::jmin (nfft, (int) (len * rate));
            juce::dsp::FFT fft (order);
            std::vector<float> buf (2 * nfft);
            std::vector<double> acc ((size_t) nfft / 2 + 1, 0.0);
            int cnt = 0;

            for (auto t : times)
            {
                progress::check();
                const auto s0 = (long) ((t + off) * rate);

                if (s0 < 0 || s0 + n > (long) x.size())
                    continue;

                std::fill (buf.begin(), buf.end(), 0.0f);

                for (int i = 0; i < n; ++i)
                    buf[(size_t) i] = x[(size_t) (s0 + i)] * (float) (0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * i / (n - 1)));

                fft.performFrequencyOnlyForwardTransform (buf.data());

                for (int b = 0; b <= nfft / 2; ++b)
                    acc[(size_t) b] += (double) buf[(size_t) b] * buf[(size_t) b];

                ++cnt;
            }

            for (auto& a : acc)
                a /= juce::jmax (1, cnt);

            return acc;
        }

        double peakHz (const std::vector<double>& sp, double binHz, double lo, double hi)
        {
            const int b0 = juce::jmax (1, (int) (lo / binHz)), b1 = juce::jmin ((int) sp.size() - 2, (int) (hi / binHz));
            int b = b0;

            for (int i = b0; i <= b1; ++i)
                if (sp[(size_t) i] > sp[(size_t) b])
                    b = i;

            if (sp[(size_t) b] <= 0.0)
                return nan;

            const double y0 = 10 * std::log10 (sp[(size_t) b - 1] + 1e-20), y1 = 10 * std::log10 (sp[(size_t) b] + 1e-20), y2 = 10 * std::log10 (sp[(size_t) b + 1] + 1e-20);
            const double den = y0 - 2 * y1 + y2;
            return (b + (den != 0.0 ? 0.5 * (y0 - y2) / den : 0.0)) * binHz;
        }

        // T20 from a line through the dB curve after the peak
        // Slope of the level over fitS after the peak, extrapolated to 20 dB
        // — only as a relative measure (hats open/closed): the first
        // 50 ms of a hat lie above the noise floor
        double slopeMs (const std::vector<double>& env, double fps, double tOn, double fitS, double stop)
        {
            const int f0 = (int) (tOn * fps);

            if (f0 < 0 || f0 + 5 >= (int) env.size())
                return nan;

            int pk = f0;

            for (int i = f0; i < juce::jmin ((int) env.size(), f0 + (int) (0.04 * fps)); ++i)
                if (env[(size_t) i] > env[(size_t) pk])
                    pk = i;

            int end = pk + (int) (fitS * fps);

            if (stop > 0.0)
                end = juce::jmin (end, (int) (stop * fps) - 2);

            end = juce::jmin (end, (int) env.size() - 1);

            if (end - pk < 4)
                return nan;

            double mx = 0, my = 0;
            const int n = end - pk + 1;

            for (int i = pk; i <= end; ++i)
                mx += i, my += env[(size_t) i];

            mx /= n, my /= n;
            double num = 0, den = 0;

            for (int i = pk; i <= end; ++i)
                num += (i - mx) * (env[(size_t) i] - my), den += (i - mx) * (i - mx);

            const double sl = num / den;
            return sl >= -1.0e-6 ? nan : juce::jmin (3000.0, 20.0 / (-sl * fps) * 1000.0);
        }

        // Tail (T20): time from the peak (up to 40 ms after the onset) until
        // the level falls D dB below it, extrapolated to 20 dB. D = 20,
        // at most down to 3 dB above the noise floor before the hit (10 dB
        // at least, else masked: nan). Measured up to the next
        // onset (stop) or maxS. Before, a line over 80-120 ms and
        // extrapolated (field test 1e): above the noise floor of the hats
        // it got flatter the shorter the sample — the tail was measured
        // "longer", kicks came to 1.3-2.2 s.
        double decayMs (const std::vector<double>& env, double fps, double tOn, double maxS, double stop)
        {
            const int f0 = (int) (tOn * fps);

            if (f0 < 2 || f0 + 5 >= (int) env.size())
                return nan;

            int pk = f0;

            for (int i = f0; i < juce::jmin ((int) env.size(), f0 + (int) (0.04 * fps)); ++i)
                if (env[(size_t) i] > env[(size_t) pk])
                    pk = i;

            double floor = 1.0e9;

            for (int i = juce::jmax (0, f0 - (int) (0.05 * fps)); i <= juce::jmax (0, f0 - (int) (0.005 * fps)); ++i)
                floor = juce::jmin (floor, env[(size_t) i]);

            const double D = juce::jmin (20.0, env[(size_t) pk] - floor - 3.0);

            if (D < 10.0)
                return nan;

            int end = pk + (int) (maxS * fps);

            if (stop > 0.0)
                end = juce::jmin (end, (int) (stop * fps) - 1);

            end = juce::jmin (end, (int) env.size() - 1);

            for (int i = pk + 1; i <= end; ++i)
                if (env[(size_t) i] <= env[(size_t) pk] - D)
                {
                    // linear between two frames
                    const double a = env[(size_t) i - 1], b = env[(size_t) i], target = env[(size_t) pk] - D;
                    const double frac = a > b ? (a - target) / (a - b) : 1.0;
                    const double t = (i - 1 - pk + frac) / fps;
                    return std::round (juce::jmin (3000.0, t * 20.0 / D * 1000.0));
                }

            return nan;
        }
    }

    std::vector<NoteHit> noteHits (const Result& r, double minLevelDb)
    {
        std::vector<NoteHit> out;

        for (auto& in : r.instruments)
        {
            const int note = in.name == "kick" ? 36 : in.name == "snare" ? 38 : in.name == "hatOpen" ? 46 : 42;

            for (auto& h : in.hits)
                if (h.levelDb >= minLevelDb)
                    out.push_back ({ h.time, note, juce::jlimit (0.05, 1.0, std::pow (10.0, h.levelDb / 20.0)) });
        }

        std::sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.time < b.time; });
        return out;
    }

    juce::String slotName (int slot)
    {
        static const char* sub[] = { "", "e", "+", "a" };
        return juce::String (slot / 4 + 1) + sub[slot % 4];
    }

    std::vector<Onset> onsets (const std::vector<float>& xIn, double rate)
    {
        std::vector<Onset> out;

        if (xIn.size() < (size_t) N * 4 || rate <= 0.0)
            return out;

        const double pad = 0.05;
        const Padded x { xIn, (size_t) (pad * rate) };
        const double fps = rate / hop;

        SuperFlux flux (rate);
        powerFrames (x, [&] (auto& power) { flux.add (power); });

        for (auto& [tf, strength] : peaks (flux.odf, fps))
            out.push_back ({ tf / fps + 0.004 - pad, strength });

        return out;
    }

    Result describe (const std::vector<float>& xIn, double rate, double bpm, double firstDownbeat, int beatsPerBar)
    {
        Result res;

        if (xIn.size() < (size_t) N * 4 || rate <= 0.0 || bpm <= 0.0)
            return res;

        // 50 ms of silence before: the first frames have no "before" — a
        // hit at 0 s would otherwise drop out. All times afterwards - pad.
        const double pad = 0.05;
        const Padded x { xIn, (size_t) (pad * rate) };
        firstDownbeat += pad;

        const double fps = rate / hop;
        const double binHz = rate / N;

        // Band power per frame, onset curve of the body band and of everything
        std::vector<std::array<double, NB>> P;
        SuperFlux bodyFlux (rate, 100.0, 1000.0), flux (rate);
        P.reserve (x.size() / hop + 1);

        progress::part (0.0, 0.95, [&]
        {
            powerFrames (x, [&] (auto& power)
            {
                auto& bands = P.emplace_back();

                for (int b = 0; b < NB; ++b)
                {
                    double s = 1.0e-15;

                    for (int k = juce::jmax (1, (int) std::ceil (edges[b] / binHz)); k * binHz < edges[b + 1] && k <= N / 2; ++k)
                        s += power[(size_t) k];

                    bands[(size_t) b] = s;
                }

                bodyFlux.add (power);
                flux.add (power);
            });
        });

        const int T = (int) P.size();

        // Onsets and their added power per band
        std::vector<Event> ev;

        const auto pks = peaks (flux.odf, fps, &bodyFlux.odf);

        // Largest rise of a band at an onset (dB): mean power of the 15 ms after
        // it against the 20 ms before. A kick or snare lifts some band by more
        // than 7 dB (a ghost snare in the tail of a snare too), the noise in
        // the tail of a snare wavers by up to ~6 dB in its narrow bands — the
        // onset curve is logarithmic and also sees those waves (Drum Kit:
        // 32 to 42 snare hits instead of 16). Not for hats: a quiet one in the
        // tail of a snare rises less.
        constexpr double minRiseDb = 7.0;

        // Hats need a rise of all their highs together (from 6 kHz): the loudest
        // frame of the 12 ms after the onset against the quietest of the 17 ms
        // before it — frame by frame, as the tail of the snare falls meanwhile.
        // Over that wide range its noise wavers by up to 1.7 dB, a hat as loud
        // as the tail rises by about 2 dB, one at velocity 25 in the Drum Kit
        // by more than 6 dB.
        constexpr double minHatRiseDb = 1.75;

        auto riseDb = [&P] (int t)
        {
            double best = -1000.0;

            for (int b = 0; b < NB; ++b)
            {
                double before = 0.0, after = 0.0;

                for (int i = t - 10; i < t - 3; ++i)
                    before += P[(size_t) i][(size_t) b] / 7.0;

                for (int i = t + 1; i <= t + 5; ++i)
                    after += P[(size_t) i][(size_t) b] / 5.0;

                best = juce::jmax (best, 10.0 * std::log10 (after / before));
            }

            return best;
        };

        auto hatRiseDb = [&P] (int t)
        {
            auto high = [&P] (int i)
            {
                double s = 0.0;

                for (int b = 0; b < NB; ++b)
                    if (centre (b) >= 6000)
                        s += P[(size_t) i][(size_t) b];

                return s;
            };

            double before = high (t), after = before;

            for (int i = t - 6; i < t; ++i)
                before = juce::jmin (before, high (i));

            for (int i = t + 1; i <= t + 4; ++i)
                after = juce::jmax (after, high (i));

            return 10.0 * std::log10 (after / before);
        };

        for (size_t pi = 0; pi < pks.size(); ++pi)
        {
            const auto [tf, strength] = pks[pi];
            const int t = (int) std::round (tf);
            // up to before the next onset: a hat shortly before the kick does not
            // take its bass along
            const int next = pi + 1 < pks.size() ? (int) std::round (pks[pi + 1].first) - 1 : T - 1;

            if (t < 12 || t > T - 8)
                continue;

            Event e;
            e.frame = t;
            e.strength = strength;
            e.riseDb = riseDb (t);
            e.hatRiseDb = hatRiseDb (t);
            e.time = tf / fps + 0.004;   // Calibration onset curve -> hit

            for (int b = 0; b < NB; ++b)
            {
                const int span = (int) (juce::jmin (0.040, juce::jmax (0.017, 2.0 / centre (b))) * fps);
                double pre = 1.0e30, post = 0.0;

                for (int i = t - 10; i <= t - 3; ++i)
                    pre = juce::jmin (pre, P[(size_t) i][(size_t) b]);

                for (int i = t; i <= juce::jmin (T - 1, t + span, juce::jmax (t, next)); ++i)
                    post = juce::jmax (post, P[(size_t) i][(size_t) b]);

                e.vec[(size_t) b] = std::sqrt (juce::jmax (0.0, post - pre));
            }

            ev.push_back (e);
        }

        res.onsets = (int) ev.size();

        if (ev.size() < 4)
        {
            res.hints.add ("too few onsets for a drum pattern");
            return res;
        }

        // NMF: kick, snare, hat, low (bass crosstalk)
        std::array<std::array<double, NB>, 4> W { bell ({ { 60, 0.6, 1.0 }, { 180, 0.6, 0.6 }, { 3000, 1.2, 0.25 } }),
                                                  bell ({ { 230, 0.5, 0.7 }, { 3000, 1.5, 0.7 } }),
                                                  bell ({ { 10000, 0.8, 1.0 } }),
                                                  bell ({ { 70, 0.5, 1.0 } }) };
        const std::array<std::function<bool (double)>, 4> carrier { [] (double c) { return c < 6000; }, [] (double c) { return c > 140; },
                                                                    [] (double c) { return c > 3000; }, [] (double c) { return c < 200; } };
        std::array<std::array<double, NB>, 4> masks {};

        for (int k = 0; k < 4; ++k)
            for (int b = 0; b < NB; ++b)
            {
                masks[(size_t) k][(size_t) b] = carrier[(size_t) k] (centre (b)) ? 1.0 : 0.0;
                W[(size_t) k][(size_t) b] *= masks[(size_t) k][(size_t) b];
            }

        // A snare rises in its body (160-1000 Hz) too; a hat hardly does.
        // Without that a loud closed hat tuned lower filled the 3 kHz part
        // of the snare template and counted as a snare (field test 3: hat
        // +8 dB, 90 snare hits instead of 42). Snare, clap and side stick
        // start at most ~21 dB below their highs, hats ~36 dB and more.
        auto hasBody = [] (const Event& e)
        {
            double body = 0.0, high = 0.0;

            for (int b = 0; b < NB; ++b)
            {
                if (centre (b) >= 160 && centre (b) < 1000)
                    body = juce::jmax (body, e.vec[(size_t) b]);
                else if (centre (b) >= 2000 && centre (b) < 11300)
                    high = juce::jmax (high, e.vec[(size_t) b]);
            }

            return body >= high * std::pow (10.0, -30.0 / 20.0);
        };

        // Kick, snare and hat hits of the given onsets; sets their level and
        // share per template
        using Hits = std::array<std::vector<const Event*>, 3>;

        auto separate = [&] (const std::vector<Event*>& on, bool withHat)
        {
            auto w = W;

            if (! withHat)
                w[2].fill (0.0);

            std::vector<std::array<double, NB>> V (on.size());

            for (int b = 0; b < NB; ++b)
            {
                std::vector<double> v;

                for (auto* e : on)
                    v.push_back (e->vec[(size_t) b]);

                const double scale = juce::jmax (1.0e-9, quantile (v, 0.9));

                for (size_t r = 0; r < on.size(); ++r)
                    V[r][(size_t) b] = v[r] / scale;
            }

            std::vector<std::array<double, 4>> A;
            nmf (V, w, masks, A, 500, 30);

            for (int k = 0; k < 4; ++k)
            {
                std::vector<double> acts;

                for (auto& a : A)
                    acts.push_back (a[(size_t) k]);

                const double ref = juce::jmax (1.0e-12, quantile (acts, 0.95));
                double wmax = 0.0;

                for (int b = 0; b < NB; ++b)
                    wmax = juce::jmax (wmax, w[(size_t) k][(size_t) b]);

                for (size_t r = 0; r < on.size(); ++r)
                {
                    double mine = 0.0, tot = 0.0;

                    for (int b = 0; b < NB; ++b)
                    {
                        if (w[(size_t) k][(size_t) b] < 0.25 * wmax)
                            continue;   // Core bands of the template

                        double all = 0.0;

                        for (int c = 0; c < 4; ++c)
                            all += A[r][(size_t) c] * w[(size_t) c][(size_t) b];

                        mine += std::pow (A[r][(size_t) k] * w[(size_t) k][(size_t) b], 2.0);
                        tot += all * all;
                    }

                    on[r]->lvl[(size_t) k] = 20.0 * std::log10 (juce::jmax (A[r][(size_t) k], 1.0e-12) / ref);
                    on[r]->share[(size_t) k] = tot > 0.0 ? mine / tot : 0.0;
                }
            }

            Hits found;

            for (auto* e : on)
                for (int k = 0; k < 3; ++k)
                {
                    const double l = e->lvl[(size_t) k], sh = e->share[(size_t) k];

                    if (k == 1 && ! hasBody (*e))
                        continue;

                    if ((l >= -6.0 && sh >= 0.02) || (l >= -20.0 && sh >= 0.7))
                        found[(size_t) k].push_back (e);
                    // Kick whose fundamental is in "low": with attack (bass has none)
                    else if (k == 0 && e->strength >= 2.0 && l >= -9.0 && e->lvl[3] >= -6.0 && e->share[3] >= 0.3)
                        found[0].push_back (e);
                }

            return found;
        };

        // Grid
        const int spb = juce::jlimit (4, 32, beatsPerBar * 4);
        res.slotsPerBar = spb;
        const double s16 = 60.0 / bpm / 4.0;

        for (auto& e : ev)
        {
            const double pos = (e.time - firstDownbeat) / s16;
            const auto k = (long) std::llround (pos);
            e.bar = (int) std::floor ((double) k / spb) + 1;
            e.slot = (int) (((k % spb) + spb) % spb);
            e.offMs = (pos - (double) k) * s16 * 1000.0;
        }

        // Hits per instrument (relative to the instrument itself)
        Hits hits;   // kick, snare, hat

        auto contains = [] (const std::vector<const Event*>& v, const Event* e) { return std::find (v.begin(), v.end(), e) != v.end(); };

        // Envelopes per band range (dB)
        auto bandEnv = [&P, T] (double lo, double hi)
        {
            std::vector<double> env ((size_t) T);

            for (int t = 0; t < T; ++t)
            {
                double s = 0.0;

                for (int b = 0; b < NB; ++b)
                    if (centre (b) >= lo && centre (b) < hi)
                        s += P[(size_t) t][(size_t) b];

                env[(size_t) t] = 10.0 * std::log10 (s + 1.0e-20);
            }

            return env;
        };

        const auto hatEnv = bandEnv (6000, 16000);

        // Without a hat in the song its template takes the highs of kick and
        // snare, and quiet snares count as hats. There is a hat if a hat hit
        // stands alone (no kick, no snare, no body), if the hat hits are
        // brighter than a drum on its own (white noise has ~4 dB more at
        // 6-18 kHz than at 1-5 kHz, a kick with a hat 9 dB and more) or if
        // their highs die away faster than a snare (20 dB in ~30 ms, a snare
        // takes 100 ms and more). Else separate again without the hat template.
        auto hasHat = [&] (const Hits& found)
        {
            std::array<std::vector<double>, 3> bright;   // with a kick, with a snare, alone
            std::vector<double> length;                  // without a kick (its click is short too)

            for (auto* e : found[2])
            {
                const bool kick = contains (found[0], e), snare = contains (found[1], e);

                if (! kick && ! snare && ! hasBody (*e))
                    return true;

                double high = 1.0e-20, mid = 1.0e-20;

                for (int b = 0; b < NB; ++b)
                {
                    const double c = centre (b), p = e->vec[(size_t) b] * e->vec[(size_t) b];

                    if (c >= 6000)
                        high += p;
                    else if (c >= 1000 && c < 5000)
                        mid += p;
                }

                bright[kick ? 0 : snare ? 1 : 2].push_back (10.0 * std::log10 (high / mid));

                if (auto ms = slopeMs (hatEnv, fps, e->time, 0.05, -1.0); ! kick && ! std::isnan (ms))
                    length.push_back (ms);
            }

            if (! length.empty() && medianOf (length) < 60.0)
                return true;

            return std::any_of (bright.begin(), bright.end(), [] (auto& v) { return ! v.empty() && medianOf (v) >= 7.0; });
        };

        // Two separations: over all onsets, and over those that rise like a hit
        // — the waves in the tail of a snare bend the templates. Kick and snare
        // must be found in both. The hats of the first one stay if their highs
        // rise: a quiet hat in the tail of a snare does not rise clearly in a
        // single band, the noise of the tail itself is no hat.
        std::vector<Event*> all, risen;

        for (auto& e : ev)
        {
            all.push_back (&e);

            if (e.riseDb >= minRiseDb)
                risen.push_back (&e);
        }

        hits = separate (all, true);

        if (risen.size() >= 4)
        {
            const auto first = hits;
            std::map<const Event*, double> hatLevel;

            for (auto* e : first[2])
                if (e->hatRiseDb >= minHatRiseDb)
                    hatLevel[e] = e->lvl[2];

            hits = separate (risen, true);

            if (hits[2].empty() ? first[2].empty() : hasHat (hits))
            {
                for (size_t k = 0; k < 2; ++k)
                    std::erase_if (hits[k], [&] (auto* e) { return ! contains (first[k], e); });

                for (auto& e : ev)
                    if (auto it = hatLevel.find (&e); it != hatLevel.end())
                    {
                        e.lvl[2] = it->second;

                        if (! contains (hits[2], &e))
                            hits[2].push_back (&e);
                    }
            }
            else
                hits = separate (risen, false);
        }

        std::vector<double> allOn;

        for (auto& e : ev)
            allOn.push_back (e.time);

        auto nextAfter = [] (double t, const std::vector<double>& times)
        {
            for (auto u : times)
                if (u > t + 0.03)
                    return u;

            return -1.0;
        };

        // Tail of kick/snare up to the next kick or snare (the
        // hats in between do not end it — the measurement takes the first
        // crossing below the threshold)
        std::vector<double> kickSnare;

        for (int k = 0; k < 2; ++k)
            for (auto* e : hits[(size_t) k])
                kickSnare.push_back (e->time);

        std::sort (kickSnare.begin(), kickSnare.end());

        // Hats open/closed by length (T20 6-16 kHz), not where a snare is at the same time
        std::map<const Event*, double> hatLen;
        std::set<const Event*> snareSet (hits[1].begin(), hits[1].end()), openSet;

        // The slope ends before the next onset (field test 1i/1k:
        // an early hat shortly before the snare read its noise as
        // open hat)
        for (auto* e : hits[2])
            if (snareSet.count (e) == 0)
            {
                double stop = -1.0;

                for (auto u : allOn)
                    if (u > e->time + 0.005)
                    {
                        stop = u;
                        break;
                    }

                if (auto d = slopeMs (hatEnv, fps, e->time, 0.05, stop); ! std::isnan (d))
                    hatLen[e] = d;
            }

        if (hatLen.size() >= 4)
        {
            std::vector<double> lg;

            for (auto& [e, d] : hatLen)
                lg.push_back (std::log (d));

            double a = *std::min_element (lg.begin(), lg.end()), b = *std::max_element (lg.begin(), lg.end());

            for (int it = 0; it < 30; ++it)
            {
                double sa = 0, sb = 0;
                int na = 0, nb = 0;

                for (auto v : lg)
                    (std::abs (v - a) <= std::abs (v - b) ? (sa += v, ++na) : (sb += v, ++nb));

                if (na == 0 || nb == 0)
                    break;

                a = sa / na, b = sb / nb;
            }

            if (b - a >= std::log (2.5))
                for (auto& [e, d] : hatLen)
                    if (std::abs (std::log (d) - b) < std::abs (std::log (d) - a))
                        openSet.insert (e);
        }

        struct Group { const char* name; int key; std::vector<const Event*> hs; };
        std::vector<Group> groups { { "kick", 0, hits[0] }, { "snare", 1, hits[1] }, { "hatClosed", 2, {} }, { "hatOpen", 2, {} } };

        for (auto* e : hits[2])
            (openSet.count (e) ? groups[3] : groups[2]).hs.push_back (e);

        std::set<int> barSet;

        for (auto& e : ev)
            if (e.bar >= 1)
                barSet.insert (e.bar);

        const int nbars = (int) barSet.size();

        for (auto& g : groups)
        {
            Instrument inst;
            inst.name = g.name;
            std::map<std::pair<int, int>, const Event*> by;

            for (auto* e : g.hs)
            {
                auto key = std::make_pair (e->bar, e->slot);

                if (by.count (key) == 0 || e->lvl[(size_t) g.key] > by[key]->lvl[(size_t) g.key])
                    by[key] = e;
            }

            if (by.empty())
            {
                res.instruments.push_back (inst);
                continue;
            }

            double top = -1.0e9;

            for (auto& [k, e] : by)
                top = juce::jmax (top, e->lvl[(size_t) g.key]);

            for (auto& [k, e] : by)
                inst.hits.push_back ({ e->time - pad, e->bar, e->slot, e->offMs, e->lvl[(size_t) g.key] - top });

            for (auto b : barSet)
            {
                juce::String pat;

                for (int i = 0; i < spb; ++i)
                {
                    auto it = by.find ({ b, i });

                    if (it == by.end())
                        pat << ".";
                    else
                    {
                        const double l = it->second->lvl[(size_t) g.key] - top;
                        pat << (l >= -4.0 ? "X" : l < -12.0 ? "g" : "x");
                    }
                }

                inst.bars.push_back ({ b, pat });
            }

            // per slot: count, level, microtiming relative to the quarters
            std::vector<double> quarter, allOff;

            for (auto& [k, e] : by)
            {
                allOff.push_back (e->offMs);

                if (k.second % 4 == 0)
                    quarter.push_back (e->offMs);
            }

            const double ref = ! quarter.empty() ? medianOf (quarter) : medianOf (allOff);

            for (int i = 0; i < spb; ++i)
            {
                std::vector<double> offs, lvs;

                for (auto& [k, e] : by)
                    if (k.second == i && k.first >= 1)
                        offs.push_back (e->offMs - ref), lvs.push_back (e->lvl[(size_t) g.key] - top);

                if ((int) offs.size() < juce::jmax (2, nbars / 3))
                    continue;

                inst.slots.push_back ({ i, (int) offs.size(), std::round (medianOf (lvs) * 10.0) / 10.0, std::round (medianOf (offs) * 10.0) / 10.0 });
            }

            // Sound from clear hits (up to -6 dB below the loudest)
            std::vector<double> times, strong;

            for (auto& [k, e] : by)
            {
                times.push_back (e->time);

                if (e->lvl[(size_t) g.key] - top >= -6.0)
                    strong.push_back (e->time);
            }

            std::sort (times.begin(), times.end());

            if (strong.empty())
                strong = times;

            if (juce::String (g.name) == "kick")
            {
                auto sp = avgSpectrum (x, rate, strong, 0.010, 0.093);
                inst.fundamentalHz = std::round (peakHz (sp, rate / 4096.0, 35, 200));
                const auto env = bandEnv (30, 200);
                std::vector<double> ds;

                for (auto t : times)
                    if (auto d = decayMs (env, fps, t, 0.6, nextAfter (t, times)); ! std::isnan (d))
                        ds.push_back (d);

                inst.decayMs = std::round (medianOf (ds));
            }
            else if (juce::String (g.name) == "snare")
            {
                auto sp = avgSpectrum (x, rate, strong, 0.0, 0.060);
                const double bh = rate / 4096.0;
                double tot = 0.0, hi = 0.0;

                for (size_t b = (size_t) (100 / bh); b < sp.size(); ++b)
                    tot += sp[b], hi += b * bh >= 1000 ? sp[b] : 0.0;

                inst.bodyHz = std::round (peakHz (sp, bh, 150, 500));
                inst.noiseShare = tot > 0 ? std::round (hi / tot * 100.0) / 100.0 : nan;
                const auto env = bandEnv (1000, 5000);
                std::vector<double> ds;

                for (auto t : strong)
                    if (auto d = decayMs (env, fps, t, 0.6, nextAfter (t, kickSnare)); ! std::isnan (d))
                        ds.push_back (d);

                inst.decayMs = std::round (medianOf (ds));
            }
            else
            {
                auto sp = avgSpectrum (x, rate, times, 0.0, 0.030);
                const double bh = rate / 4096.0;
                double sw = 0.0, s = 0.0;

                for (size_t b = (size_t) (2000 / bh); b < sp.size(); ++b)
                    sw += sp[b], s += sp[b] * b * bh;

                inst.brightnessHz = sw > 0 ? std::round (s / sw) : nan;
                std::vector<double> ls;

                for (auto& [k, e] : by)
                    if (hatLen.count (e))
                        ls.push_back (hatLen[e]);

                inst.decayMs = std::round (medianOf (ls));
            }

            res.instruments.push_back (inst);
        }

        // Repetition: 1 or 2 bars (kick + snare)
        {
            auto pat = [&res] (const juce::String& name, int bar)
            {
                for (auto& in : res.instruments)
                    if (in.name == name)
                        for (auto& [b, p] : in.bars)
                            if (b == bar)
                                return p.replaceCharacters ("Xxg", "###");

                return juce::String();
            };

            // Bars without kick and snare (tail, pause) do not count
            auto playing = [&] (int bar) { return pat ("kick", bar).containsChar ('#') || pat ("snare", bar).containsChar ('#'); };

            auto sim = [&] (int lag)
            {
                double s = 0.0;
                int n = 0;

                for (auto b : barSet)
                    if (barSet.count (b + lag) && playing (b) && playing (b + lag))
                        for (auto* name : { "kick", "snare" })
                        {
                            auto p = pat (name, b), q = pat (name, b + lag);

                            if (p.isEmpty() || q.isEmpty())
                                continue;

                            int same = 0;

                            for (int i = 0; i < p.length(); ++i)
                                same += p[i] == q[i] ? 1 : 0;

                            s += (double) same / p.length();
                            ++n;
                        }

                return n > 0 ? s / n : 0.0;
            };

            const double s1 = sim (1), s2 = sim (2);

            if (nbars >= 4 && s2 > s1 + 0.04 && s2 >= 0.9)
            {
                res.patternRepeat = 2;
                res.hints.add (juce::String::fromUTF8 ("the pattern repeats every 2 bars — odd and even bars differ (build it as a 2-bar pattern)"));
            }
        }

        res.valid = true;
        return res;
    }
}
