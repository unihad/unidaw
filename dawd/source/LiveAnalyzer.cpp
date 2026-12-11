#include "LiveAnalyzer.h"
#include "LiveLoudness.h"
#include "Dawd.h"

#include <juce_dsp/juce_dsp.h>

#include <cmath>

namespace dawd
{
    juce::var analyzeRing (const LiveRing& ring, double sampleRate)
    {
        constexpr int order = 12, n = 1 << order;   // 4096 frames, ~90 ms at 44.1 kHz
        std::vector<float> l ((size_t) n), r ((size_t) n);
        ring.read (l.data(), r.data(), n);

        // Peak and correlation of the window
        double sll = 0, srr = 0, slr = 0;
        float peak = 0.0f;

        for (int i = 0; i < n; ++i)
        {
            sll += (double) l[(size_t) i] * l[(size_t) i];
            srr += (double) r[(size_t) i] * r[(size_t) i];
            slr += (double) l[(size_t) i] * r[(size_t) i];
            peak = juce::jmax (peak, std::abs (l[(size_t) i]), std::abs (r[(size_t) i]));
        }

        const bool silent = peak < 1.0e-4f;   // below -80 dBFS
        auto round = [] (double v, double f) { return std::round (v * f) / f; };

        // Goniometer: the last 1024 frames, every 4th
        juce::Array<juce::var> points;

        if (! silent)
            for (int i = n - 1024; i < n; i += 4)
                points.add (juce::Array<juce::var> { round (l[(size_t) i], 1000.0), round (r[(size_t) i], 1000.0) });

        // Spectrum: Hann window, power mean of both sides — a sine of
        // amplitude A in both channels reads 20 log10 (A) in its band
        juce::dsp::FFT fft (order);
        std::vector<float> fl ((size_t) n * 2, 0.0f), fr ((size_t) n * 2, 0.0f);
        double wsum = 0;

        for (int i = 0; i < n; ++i)
        {
            const auto w = 0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * i / (n - 1));
            wsum += w;
            fl[(size_t) i] = (float) (l[(size_t) i] * w);
            fr[(size_t) i] = (float) (r[(size_t) i] * w);
        }

        fft.performFrequencyOnlyForwardTransform (fl.data(), true);
        fft.performFrequencyOnlyForwardTransform (fr.data(), true);

        const double binHz = sampleRate / n;
        juce::Array<juce::var> freqs, db;

        for (int k = 0; k < 60; ++k)   // 1/6 octave from 20 Hz to 18 kHz
        {
            const double fc = 20.0 * std::pow (2.0, k / 6.0);
            int lo = (int) std::ceil (fc * std::pow (2.0, -1.0 / 12.0) / binHz);
            int hi = (int) std::floor (fc * std::pow (2.0, 1.0 / 12.0) / binHz);

            if (hi < lo)   // narrower than one bin: the nearest bin
                lo = hi = (int) std::round (fc / binHz);

            lo = juce::jlimit (1, n / 2 - 1, lo);
            hi = juce::jlimit (1, n / 2 - 1, hi);
            double best = 0;

            for (int b = lo; b <= hi; ++b)
                best = juce::jmax (best, std::sqrt ((fl[(size_t) b] * (double) fl[(size_t) b] + fr[(size_t) b] * (double) fr[(size_t) b]) / 2.0));

            const double amp = 2.0 * best / wsum;
            freqs.add (round (fc, 10.0));
            db.add (round (juce::jmax (-100.0, 20.0 * std::log10 (amp + 1.0e-12)), 10.0));
        }

        auto spectrum = new juce::DynamicObject();
        spectrum->setProperty ("freqs", freqs);
        spectrum->setProperty ("db", db);

        auto stereo = new juce::DynamicObject();
        stereo->setProperty ("correlation", silent || sll <= 0 || srr <= 0 ? juce::var() : juce::var (round (slr / std::sqrt (sll * srr), 100.0)));
        stereo->setProperty ("points", points);

        auto o = new juce::DynamicObject();
        o->setProperty ("spectrum", juce::var (spectrum));
        o->setProperty ("stereo", juce::var (stereo));
        o->setProperty ("peakDb", round (juce::jmax (-100.0, 20.0 * std::log10 (peak + 1.0e-12)), 10.0));
        o->setProperty ("windowSec", round (n / sampleRate, 1000.0));
        return juce::var (o);
    }

    void detachLiveScopes (DawdContext& ctx)
    {
        for (auto& [id, s] : ctx.liveScopes)
            if (s->measurer != nullptr)
            {
                s->measurer->removeAudioTap (*s);
                s->measurer = nullptr;
            }
    }

    void restartLiveLoudness (DawdContext& ctx)
    {
        if (ctx.loudness != nullptr)
            ctx.loudness->restart();

        for (auto& [id, s] : ctx.liveScopes)
            s->restart();
    }
}
