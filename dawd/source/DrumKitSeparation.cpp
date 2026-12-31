#include "DrumKitSeparation.h"
#include "DrumAnalysis.h"
#include "Resources.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <memory>
#include <random>

#if UNIDAW_WITH_ONNX
 #include <onnxruntime_cxx_api.h>
#endif

namespace dawd::drumkit
{
    namespace
    {
        juce::File modelFile (const char* name) { return resourceDir ("models").getChildFile (name); }

       #if UNIDAW_WITH_ONNX
        constexpr int fftOrder = 10, fftSize = 1 << fftOrder, hop = 256, bins = fftSize / 2 + 1;
        constexpr int mels = 128, drumCount = 9, kits = 6, oneShot = 44100;
        constexpr int shotFrames = 172;      // one-shot of 1 s in frames
        constexpr int toms = 3, cymbals = 4;

        // Order of the model: crash, ride, closed/open hat, kick, snare, high/mid/low tom
        constexpr std::array<int, drumCount> partOf { 4, 4, 2, 2, 0, 1, 3, 3, 3 };

        struct Hit { int frame; float gain; };

        // Spectra with a periodic Hann window, frames centered on i * hop
        // (reflected at the edges, like torch.stft)
        struct Stft
        {
            juce::dsp::FFT fft { fftOrder };
            std::vector<float> window = std::vector<float> ((size_t) fftSize);
            std::vector<float> work = std::vector<float> ((size_t) fftSize * 2);

            Stft()
            {
                for (int i = 0; i < fftSize; ++i)
                    window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * i / fftSize));
            }

            // Spectrum of frame i; valid until the next call
            const std::complex<float>* forward (const std::vector<float>& x, int frame)
            {
                const auto n = (juce::int64) x.size();
                const auto start = (juce::int64) frame * hop - fftSize / 2;

                for (int i = 0; i < fftSize; ++i)
                {
                    auto p = start + i;

                    if (p < 0)
                        p = -p;
                    else if (p >= n)
                        p = 2 * n - 2 - p;

                    work[(size_t) i] = p >= 0 && p < n ? x[(size_t) p] * window[(size_t) i] : 0.0f;
                }

                std::fill (work.begin() + fftSize, work.end(), 0.0f);
                fft.performRealOnlyForwardTransform (work.data(), true);
                return reinterpret_cast<const std::complex<float>*> (work.data());
            }

            void magnitudes (const std::vector<float>& x, int frame, float* dest)
            {
                auto* s = forward (x, frame);

                for (int b = 0; b < bins; ++b)
                    dest[b] = std::abs (s[b]);
            }

            // Overlap-add of a spectrum at frame i
            void addInverse (const std::vector<std::complex<float>>& s, int frame, std::vector<float>& dest)
            {
                std::fill (work.begin(), work.end(), 0.0f);
                std::copy_n (reinterpret_cast<const float*> (s.data()), bins * 2, work.begin());
                fft.performRealOnlyInverseTransform (work.data());
                const auto start = (juce::int64) frame * hop - fftSize / 2;

                for (int i = 0; i < fftSize; ++i)
                    if (auto p = start + i; p >= 0 && p < (juce::int64) dest.size())
                        dest[(size_t) p] += work[(size_t) i] * window[(size_t) i];
            }
        };

        // Triangular mel filters (HTK scale, no normalization, 0 Hz to
        // Nyquist — torchaudio defaults), row per bin
        std::vector<float> melFilters()
        {
            auto toMel = [] (double f) { return 2595.0 * std::log10 (1.0 + f / 700.0); };
            auto toHz = [] (double m) { return 700.0 * (std::pow (10.0, m / 2595.0) - 1.0); };
            std::vector<double> edge ((size_t) mels + 2);

            for (size_t i = 0; i < edge.size(); ++i)
                edge[i] = toHz (toMel (sampleRate / 2.0) * (double) i / (double) (mels + 1));

            std::vector<float> w ((size_t) (bins * mels));

            for (int b = 0; b < bins; ++b)
            {
                const auto f = sampleRate * b / fftSize;

                for (size_t m = 0; m < (size_t) mels; ++m)
                    w[(size_t) b * mels + m] = (float) std::max (0.0, std::min ((f - edge[m]) / (edge[m + 1] - edge[m]),
                                                                              (edge[m + 2] - f) / (edge[m + 2] - edge[m + 1])));
            }

            return w;
        }

        // Peaks of an activation (rule and constants of the model's authors,
        // threshold 0.1 above the local mean)
        std::vector<int> pickPeaks (const std::vector<float>& a)
        {
            constexpr int reach = 8, average = 17, wait = 10;
            const auto n = (int) a.size();
            std::vector<int> peaks;

            for (int i = 0; i < n; ++i)
            {
                const auto v = a[(size_t) i];
                const auto from = a.begin() + std::max (0, i - reach), to = a.begin() + std::min (n, i + reach);

                if (v < *std::max_element (from, to))
                    continue;

                const int m0 = std::max (0, i - average), m1 = std::min (n, i + average);
                float mean = 0.0f;

                for (int j = m0; j < m1; ++j)
                    mean += a[(size_t) j];

                if (v < mean / (float) (m1 - m0) + 0.1f || (! peaks.empty() && i - peaks.back() <= wait))
                    continue;

                peaks.push_back (i);
            }

            return peaks;
        }

        // Onsets of the audio (rise per mel band against three frames before)
        std::vector<int> onsetFrames (const std::vector<float>& logMel, int frames)
        {
            std::vector<float> flux ((size_t) frames, 0.0f);

            for (int i = 3; i < frames; ++i)
            {
                const auto* now = logMel.data() + (size_t) i * mels;
                const auto* before = logMel.data() + (size_t) (i - 3) * mels;

                for (int m = 0; m < mels; ++m)
                    flux[(size_t) i] += std::max (0.0f, now[m] - std::max ({ before[std::max (0, m - 1)], before[m], before[std::min (mels - 1, m + 1)] }));
            }

            auto sorted = flux;
            const auto at = sorted.begin() + (long) (0.995 * (double) (sorted.size() - 1));
            std::nth_element (sorted.begin(), at, sorted.end());
            const auto floor = 0.15f * std::max (*at, 1.0e-6f);
            std::vector<int> onsets;

            for (int i = 0; i < frames; ++i)
                if (const auto v = flux[(size_t) i]; v > floor
                    && v >= *std::max_element (flux.begin() + std::max (0, i - 5), flux.begin() + std::min (frames, i + 6)))
                    onsets.push_back (i);

            return onsets;
        }

        // Hits of describeDrums as frames, in the order of the model
        std::array<std::vector<int>, drumCount> detectHits (const std::vector<float>& mono)
        {
            std::array<std::vector<int>, drumCount> found;

            for (auto& h : drums::noteHits (drums::describe (mono, sampleRate, 240.0, 0.0, 4)))
            {
                const auto frame = juce::roundToInt (h.time * sampleRate / hop);
                found[h.note == 36 ? 4 : h.note == 38 ? 5 : h.note == 42 ? 2 : 3].push_back (frame);

                // It knows no cymbals and calls a crash an open hat: offer
                // both, the fit of the gains decides
                if (h.note == 46)
                    found[0].push_back (frame);
            }

            return found;
        }

        std::unique_ptr<Ort::Session> openSession (Ort::Env& env, const char* name)
        {
            Ort::SessionOptions so;
            so.SetIntraOpNumThreads (juce::jmax (1, juce::SystemStats::getNumCpus() - 1));
            so.DisableCpuMemArena();
            return std::make_unique<Ort::Session> (env, modelFile (name).getFullPathName().toRawUTF8(), so);
        }
       #endif
    }

    juce::String available()
    {
       #if UNIDAW_WITH_ONNX
        for (auto* name : { "idm-analyse.onnx", "idm-synth.onnx" })
            if (! modelFile (name).existsAsFile())
                return "drum kit model missing (" + modelFile (name).getFullPathName()
                       + juce::String::fromUTF8 (") — run unidaw-fetch-models (AppImage: fetch-models; source tree: tools/fetch_ml.sh)");

        return {};
       #else
        return juce::String::fromUTF8 ("unidaw was built without ONNX Runtime — run tools/fetch_ml.sh, then rebuild (bash tests/run.sh)");
       #endif
    }

    static bool separatePadded (const std::vector<float>& left, const std::vector<float>& right, Parts& out,
                                const std::function<bool (double)>& progress, juce::String& error)
    {
        if ((error = available()).isNotEmpty())
            return false;

       #if UNIDAW_WITH_ONNX
        try
        {
            auto step = [&] (double p) { if (progress (p)) return true; error = "cancelled"; return false; };
            const auto total = left.size();
            const int frames = (int) ((total + hop - 1) / hop) + 1;
            out.assign (partNames.size(), {});

            for (auto& part : out)
                for (auto& ch : part)
                    ch.assign (total, 0.0f);

            // Mono at full scale: the model misses hits in quiet audio
            std::vector<float> mono ((size_t) (frames - 1) * hop, 0.0f);
            float peak = 0.0f;

            for (size_t i = 0; i < total; ++i)
            {
                mono[i] = 0.5f * (left[i] + right[i]);
                peak = std::max (peak, std::abs (mono[i]));
            }

            if (peak < 1.0e-6f)
                return true;   // silence: every part is silent

            for (auto& v : mono)
                v /= peak;

            Stft stft;
            const auto filters = melFilters();
            std::vector<float> mag ((size_t) frames * bins), mel ((size_t) frames * mels), onsetMel (mel.size());

            for (int i = 0; i < frames; ++i)
            {
                auto* m = mag.data() + (size_t) i * bins;
                stft.magnitudes (mono, i, m);

                for (int k = 0; k < mels; ++k)
                {
                    float p = 0.0f;

                    for (int b = 0; b < bins; ++b)
                        p += filters[(size_t) (b * mels + k)] * m[b] * m[b];

                    mel[(size_t) (i * mels + k)] = std::log (p + 1.0e-6f);
                    onsetMel[(size_t) (i * mels + k)] = std::log10 (0.25f * p + 1.0e-4f);
                }
            }

            if (! step (0.05))
                return false;

            static Ort::Env env (ORT_LOGGING_LEVEL_WARNING, "dawd-drumkit");
            auto mem = Ort::MemoryInfo::CreateCpu (OrtDeviceAllocator, OrtMemTypeDefault);

            // Hits, velocities and kit profile, 30 s at a time with 1 s around it
            std::vector<std::vector<float>> onset (drumCount, std::vector<float> ((size_t) frames)), velocity = onset;
            std::array<double, kits> kitVotes {};
            {
                auto session = openSession (env, "idm-analyse.onnx");
                const char* inNames[] = { "mel" };
                const char* outNames[] = { "onset", "velocity", "embedding", "gain" };
                constexpr int chunk = 5168, around = 172;

                for (int at = 0; at < frames; at += chunk)
                {
                    const int from = std::max (0, at - around), to = std::min (frames, at + chunk + around), n = to - from;
                    std::vector<float> input ((size_t) (n * mels));

                    for (int i = 0; i < n; ++i)
                        for (int k = 0; k < mels; ++k)
                            input[(size_t) (k * n + i)] = mel[(size_t) ((from + i) * mels + k)];

                    const std::array<int64_t, 4> shape { 1, 1, mels, n };
                    auto in = Ort::Value::CreateTensor<float> (mem, input.data(), input.size(), shape.data(), shape.size());
                    auto res = session->Run (Ort::RunOptions { nullptr }, inNames, &in, 1, outNames, 4);
                    const auto stride = (int) res[0].GetTensorTypeAndShapeInfo().GetShape()[2];   // a few frames longer than n
                    const auto *o = res[0].GetTensorData<float>(), *v = res[1].GetTensorData<float>(),
                               *e = res[2].GetTensorData<float>(), *g = res[3].GetTensorData<float>();
                    double energy = 0.0;

                    for (int i = at; i < std::min (frames, at + chunk); ++i)
                    {
                        for (int d = 0; d < drumCount; ++d)
                        {
                            onset[(size_t) d][(size_t) i] = o[d * stride + i - from];
                            velocity[(size_t) d][(size_t) i] = v[d * stride + i - from] * g[d];
                        }

                        for (int b = 0; b < bins; ++b)
                            energy += mag[(size_t) i * bins + (size_t) b];
                    }

                    for (size_t k = 0; k < kits; ++k)
                        kitVotes[k] += energy * e[k];

                    if (! step (0.05 + 0.25 * std::min (1.0, (double) (at + chunk) / frames)))
                        return false;
                }
            }

            // One one-shot per drum for the kit that fits best. The noise is
            // the same every time: the same audio gives the same parts.
            // Kept per kit (1.6 MB): synthesizing takes longer than the rest.
            // Only the one job thread gets here.
            static std::array<std::vector<std::vector<float>>, kits> shotsOfKit;
            const auto bestKit = (size_t) (std::max_element (kitVotes.begin(), kitVotes.end()) - kitVotes.begin());
            auto& shots = shotsOfKit[bestKit];

            if (shots.empty())
            {
                auto session = openSession (env, "idm-synth.onnx");
                std::array<float, kits> kit {};
                kit[bestKit] = 1.0f;
                std::vector<float> noise ((size_t) (drumCount * oneShot));
                std::mt19937 rng (1);
                std::normal_distribution<float> gauss;

                for (auto& v : noise)
                    v = gauss (rng);

                const std::array<int64_t, 2> kitShape { 1, kits };
                const std::array<int64_t, 3> noiseShape { drumCount, 1, oneShot };
                std::array<Ort::Value, 2> in { Ort::Value::CreateTensor<float> (mem, kit.data(), kit.size(), kitShape.data(), kitShape.size()),
                                               Ort::Value::CreateTensor<float> (mem, noise.data(), noise.size(), noiseShape.data(), noiseShape.size()) };
                const char* inNames[] = { "embedding", "noise" };
                const char* outNames[] = { "samples" };
                auto res = session->Run (Ort::RunOptions { nullptr }, inNames, in.data(), in.size(), outNames, 1);
                const auto* s = res[0].GetTensorData<float>();

                for (int d = 0; d < drumCount; ++d)
                    shots.emplace_back (s + d * oneShot, s + (d + 1) * oneShot);
            }

            if (! step (0.55))
                return false;

            // Hits per drum: the clear peaks, plus unsure ones at an onset of the
            // audio, plus those of unidaw's own detector (the model does not know
            // the snare of an electronic kit). Its grid is only a raster of 62 ms.
            const auto detected = detectHits (mono);
            const auto onsets = onsetFrames (onsetMel, frames);
            std::vector<std::vector<Hit>> hits (drumCount);

            for (size_t d = 0; d < drumCount; ++d)
            {
                auto peaks = pickPeaks (onset[d]);

                for (auto f : onsets)
                {
                    const auto from = onset[d].begin() + std::max (0, f - 4), to = onset[d].begin() + std::min (frames, f + 5);
                    const auto best = std::max_element (from, to);
                    const auto at = (int) (best - onset[d].begin());

                    // A deep electronic kick looks like a tom to the model
                    if (partOf[d] == toms && std::any_of (detected[4].begin(), detected[4].end(), [at] (int k) { return std::abs (k - at) <= 4; }))
                        continue;

                    if (*best > 0.01f && std::all_of (peaks.begin(), peaks.end(), [at] (int p) { return std::abs (p - at) > 8; }))
                        peaks.push_back (at);
                }

                for (auto at : detected[d])
                    if (at < frames && std::all_of (peaks.begin(), peaks.end(), [at] (int p) { return std::abs (p - at) > 8; }))
                        peaks.push_back (at);

                for (auto p : peaks)
                    hits[d].push_back ({ p, velocity[d][(size_t) p] + 1.0e-6f });
            }

            // Fit the gains of the hits to the audio (multiplicative updates of a
            // non-negative model with fixed spectra)
            std::vector<std::vector<float>> shotMag (drumCount, std::vector<float> ((size_t) (shotFrames * bins)));

            for (size_t d = 0; d < drumCount; ++d)
            {
                auto padded = shots[d];
                padded.resize (padded.size() + fftSize / 2, 0.0f);

                for (int i = 0; i < shotFrames; ++i)
                    stft.magnitudes (padded, i, shotMag[d].data() + (size_t) i * bins);

                for (auto& v : shotMag[d])
                    v += 1.0e-5f;
            }

            constexpr int rounds = 8;
            std::vector<float> model (mag.size());

            for (int round = 0; round < rounds; ++round)
            {
                std::fill (model.begin(), model.end(), 1.0e-7f);

                for (size_t d = 0; d < drumCount; ++d)
                    for (auto& h : hits[d])
                        juce::FloatVectorOperations::addWithMultiply (model.data() + (size_t) h.frame * bins, shotMag[d].data(), h.gain,
                                                                      std::min (shotFrames, frames - h.frame) * bins);

                for (size_t i = 0; i < model.size(); ++i)
                    model[i] = mag[i] / model[i];

                for (size_t d = 0; d < drumCount; ++d)
                    for (auto& h : hits[d])
                    {
                        const auto n = (size_t) (std::min (shotFrames, frames - h.frame) * bins);
                        const auto* w = shotMag[d].data();
                        const auto* r = model.data() + (size_t) h.frame * bins;
                        float num = 0.0f, den = 1.0e-7f;

                        for (size_t i = 0; i < n; ++i)
                        {
                            num += w[i] * r[i];
                            den += w[i];
                        }

                        h.gain *= num / den;
                    }

                if (! step (0.55 + 0.25 * (round + 1) / rounds))
                    return false;
            }

            // The model per part as audio, its spectra are the mask
            std::vector<std::vector<float>> guess (drumCount);

            for (size_t d = 0; d < drumCount; ++d)
            {
                if (hits[d].empty())
                    continue;

                guess[d].assign (mono.size(), 0.0f);

                for (auto& h : hits[d])
                    if (const auto at = (size_t) h.frame * hop; at < mono.size())
                        juce::FloatVectorOperations::addWithMultiply (guess[d].data() + at, shots[d].data(), h.gain,
                                                                      (int) std::min ((size_t) oneShot, mono.size() - at));
            }

            std::vector<float> weight (total, 0.0f), one ((size_t) bins);
            std::array<std::vector<float>, partNames.size()> mask;
            std::array<std::vector<std::complex<float>>, 2> source;
            std::vector<std::complex<float>> masked ((size_t) bins);

            for (int i = 0; i < frames; ++i)
            {
                for (auto& m : mask)
                    m.assign ((size_t) bins, 0.0f);

                // Rest without a hit: cymbals ring longer than a one-shot
                std::fill (mask[cymbals].begin(), mask[cymbals].end(), 0.01f);

                for (size_t d = 0; d < drumCount; ++d)
                    if (! guess[d].empty())
                    {
                        stft.magnitudes (guess[d], i, one.data());
                        juce::FloatVectorOperations::add (mask[(size_t) partOf[d]].data(), one.data(), bins);
                    }

                for (size_t c = 0; c < 2; ++c)
                {
                    auto* s = stft.forward (c == 0 ? left : right, i);
                    source[c].assign (s, s + bins);
                }

                for (size_t p = 0; p < mask.size(); ++p)
                    for (size_t c = 0; c < 2; ++c)
                    {
                        for (size_t b = 0; b < (size_t) bins; ++b)
                            masked[b] = source[c][b] * (mask[p][b] / (mask[0][b] + mask[1][b] + mask[2][b] + mask[3][b] + mask[4][b]));

                        stft.addInverse (masked, i, out[p][c]);
                    }

                for (int k = 0; k < fftSize; ++k)
                    if (auto p = (juce::int64) i * hop - fftSize / 2 + k; p >= 0 && p < (juce::int64) total)
                        weight[(size_t) p] += stft.window[(size_t) k] * stft.window[(size_t) k];

                if (i % 500 == 0 && ! step (0.8 + 0.2 * i / frames))
                    return false;
            }

            for (auto& part : out)
                for (auto& ch : part)
                    for (size_t i = 0; i < total; ++i)
                        ch[i] /= std::max (weight[i], 1.0e-8f);

            progress (1.0);
            return true;
        }
        catch (const Ort::Exception& e)
        {
            error = juce::String ("drum kit separation failed: ") + e.what();
            return false;
        }
       #else
        juce::ignoreUnused (left, right, out, progress);
        return false;
       #endif
    }

    bool separate (const std::vector<float>& left, const std::vector<float>& right, Parts& out,
                   const std::function<bool (double)>& progress, juce::String& error)
    {
        // Silence in front: a loop starts with a hit on its first sample, and
        // a hit is only seen as a rise
        constexpr size_t lead = 11008;   // 0.25 s, whole frames
        auto padded = [] (const std::vector<float>& x)
        {
            std::vector<float> y (lead + x.size(), 0.0f);
            std::copy (x.begin(), x.end(), y.begin() + (long) lead);
            return y;
        };

        if (! separatePadded (padded (left), padded (right), out, progress, error))
            return false;

        for (auto& part : out)
            for (auto& ch : part)
                ch.erase (ch.begin(), ch.begin() + (long) lead);

        return true;
    }
}
