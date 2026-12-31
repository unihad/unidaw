#include "PitchCorrection.h"
#include "Progress.h"

#include <algorithm>
#include <cmath>
#include <iterator>

#if UNIDAW_WITH_RUBBERBAND
 #include <rubberband/rubberband/RubberBandStretcher.h>
#endif

namespace dawd::pitchcorr
{
    float Curve::at (double t) const
    {
        const auto i = (long) std::lround (t / hop);
        return i >= 0 && i < (long) midi.size() ? midi[(size_t) i] : 0.0f;
    }

    Curve track (const std::vector<float>& x, double sr, const std::function<bool()>& stop)
    {
        Curve c;
        const int hopN = juce::jmax (1, (int) std::lround (sr * c.hop));
        const int W = (int) std::lround (sr * 0.025);
        const int tauMin = juce::jmax (2, (int) (sr / 1000.0));
        const int tauMax = (int) std::ceil (sr / 65.0);
        const auto n = (long) x.size();
        const long frames = (n + hopN - 1) / hopN;
        const float gate = std::pow (10.0f, -50.0f / 20.0f);
        std::vector<double> d ((size_t) tauMax + 2), cm ((size_t) tauMax + 2);
        auto sample = [&] (long i) { return i >= 0 && i < n ? x[(size_t) i] : 0.0f; };
        c.midi.assign ((size_t) frames, 0.0f);

        for (long f = 0; f < frames; ++f)
        {
            if (stop != nullptr && stop())
                break;

            if (f % 64 == 0)
                progress::at ((double) f / (double) frames);

            const long s0 = f * hopN - W / 2;
            double e = 0.0;

            for (int j = 0; j < W; ++j)
                e += (double) sample (s0 + j) * sample (s0 + j);

            if (std::sqrt (e / W) < gate)
                continue;

            // Difference function and its cumulative mean normalisation
            for (int tau = 1; tau <= tauMax; ++tau)
            {
                double sum = 0.0;

                for (int j = 0; j < W; ++j)
                {
                    const double v = (double) sample (s0 + j) - sample (s0 + j + tau);
                    sum += v * v;
                }

                d[(size_t) tau] = sum;
            }

            double run = 0.0;
            cm[0] = 1.0;

            for (int tau = 1; tau <= tauMax; ++tau)
            {
                run += d[(size_t) tau];
                cm[(size_t) tau] = run > 0.0 ? d[(size_t) tau] * tau / run : 1.0;
            }

            // First dip below the threshold, down to its minimum; else the
            // global minimum if it is clear enough
            int best = -1;

            for (int tau = tauMin; tau <= tauMax; ++tau)
                if (cm[(size_t) tau] < 0.15)
                {
                    while (tau + 1 <= tauMax && cm[(size_t) tau + 1] < cm[(size_t) tau])
                        ++tau;

                    best = tau;
                    break;
                }

            if (best < 0)
            {
                best = tauMin;

                for (int tau = tauMin; tau <= tauMax; ++tau)
                    if (cm[(size_t) tau] < cm[(size_t) best])
                        best = tau;

                if (cm[(size_t) best] > 0.3)
                    continue;
            }

            // Parabola through the three points around the minimum
            double tauF = best;

            if (best > tauMin && best < tauMax)
            {
                const double a = cm[(size_t) best - 1], b = cm[(size_t) best], cc = cm[(size_t) best + 1];
                const double den = a - 2.0 * b + cc;

                if (std::abs (den) > 1.0e-12)
                    tauF += 0.5 * (a - cc) / den;
            }

            const double hz = sr / tauF;
            c.midi[(size_t) f] = (float) (69.0 + 12.0 * std::log2 (hz / 440.0));
        }

        // Median of 5 against single outliers (only between voiced frames)
        auto raw = c.midi;

        for (size_t i = 2; i + 2 < raw.size(); ++i)
        {
            float w[5] = { raw[i - 2], raw[i - 1], raw[i], raw[i + 1], raw[i + 2] };

            if (std::any_of (std::begin (w), std::end (w), [] (float v) { return v <= 0.0f; }))
                continue;

            std::nth_element (w, w + 2, w + 5);
            c.midi[i] = w[2];
        }

        return c;
    }

    namespace
    {
        double quantile (std::vector<float> v, double q)
        {
            if (v.empty())
                return 0.0;

            std::sort (v.begin(), v.end());
            return v[(size_t) juce::jlimit (0, (int) v.size() - 1, (int) std::lround (q * (double) (v.size() - 1)))];
        }
    }

    std::vector<Note> fitNotes (Curve& curve, std::vector<Note> notes)
    {
        std::sort (notes.begin(), notes.end(), [] (const Note& a, const Note& b) { return a.start < b.start; });

        // basic-pitch is polyphonic: under a sharp formant it hears a loud
        // overtone as a second note over the sung one. A note more than half an
        // octave off the curve goes if another one on the curve covers at least
        // half of it - before the overlaps are trimmed, else it cuts that one
        auto overtone = [&] (const Note& n)
        {
            progress::check();
            std::vector<float> voiced;

            for (double t = n.start; t < n.end; t += curve.hop)
                if (const float v = curve.at (t); v > 0.0f)
                    voiced.push_back (v);

            if (voiced.empty())
                return false;

            const double c = quantile (voiced, 0.5);

            return std::abs (n.pitch - c) > 6.0
                && std::any_of (notes.begin(), notes.end(), [&] (const Note& m)
                   {
                       return std::abs (m.pitch - c) <= 1.0
                           && juce::jmin (m.end, n.end) - juce::jmax (m.start, n.start) >= 0.5 * (n.end - n.start);
                   });
        };

        std::vector<Note> sung;
        std::copy_if (notes.begin(), notes.end(), std::back_inserter (sung), [&] (const Note& n) { return ! overtone (n); });
        notes = std::move (sung);

        for (size_t i = 1; i < notes.size(); ++i)
            if (notes[i].start < notes[i - 1].end)
                notes[i - 1].end = notes[i].start;

        notes.erase (std::remove_if (notes.begin(), notes.end(), [] (const Note& n) { return n.end - n.start < 0.05; }), notes.end());

        // Curve folded into the octave of the note, centre and drift of
        // its inner 80 %
        auto measure = [&curve] (Note& n)
        {
            const auto a = (size_t) juce::jmax (0L, (long) std::ceil (n.start / curve.hop));
            const auto b = (size_t) juce::jmin ((long) curve.midi.size(), (long) std::ceil (n.end / curve.hop));
            const double len = n.end - n.start;
            std::vector<float> inner;

            for (auto k = a; k < b; ++k)
            {
                auto& v = curve.midi[k];

                if (v <= 0.0f)
                    continue;

                while (v - (float) n.pitch > 6.0f) v -= 12.0f;
                while (v - (float) n.pitch < -6.0f) v += 12.0f;

                const double t = (double) k * curve.hop;

                if (t >= n.start + 0.1 * len && t <= n.end - 0.1 * len)
                    inner.push_back (v);
            }

            n.center = inner.empty() ? (double) n.pitch : quantile (inner, 0.5);
            n.drift = inner.empty() ? 0.0 : quantile (inner, 0.9) - quantile (inner, 0.1);
        };

        for (auto& n : notes)
        {
            progress::check();
            measure (n);
        }

        // basic-pitch splits a long held note now and then (a note between
        // two semitones even into both): the same measured semitone without
        // a gap is one note
        for (size_t i = 1; i < notes.size();)
            if (std::lround (notes[i].center) == std::lround (notes[i - 1].center) && notes[i].start - notes[i - 1].end < 0.02)
            {
                auto& n = notes[i - 1];
                n.end = juce::jmax (n.end, notes[i].end);
                n.pitch = (int) std::lround (n.center);
                notes.erase (notes.begin() + (long) i);
                measure (n);
            }
            else
                ++i;

        return notes;
    }

    std::vector<int> scaleClasses (const juce::String& scale)
    {
        auto s = scale.trim().toLowerCase();

        if (s.isEmpty() || s == "chromatic")
            return { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };

        auto parts = juce::StringArray::fromTokens (s, " ", "");
        parts.removeEmptyStrings();

        if (parts.size() != 2)
            return {};

        static const char* names[] = { "c", "c#", "d", "d#", "e", "f", "f#", "g", "g#", "a", "a#", "b" };
        static const char* flats[] = { "c", "db", "d", "eb", "e", "f", "gb", "g", "ab", "a", "bb", "b" };
        int root = -1;

        for (int i = 0; i < 12; ++i)
            if (parts[0] == names[i] || parts[0] == flats[i])
                root = i;

        static const int major[] = { 0, 2, 4, 5, 7, 9, 11 }, minor[] = { 0, 2, 3, 5, 7, 8, 10 };
        const int* steps = parts[1] == "major" ? major : parts[1] == "minor" ? minor : nullptr;

        if (root < 0 || steps == nullptr)
            return {};

        std::vector<int> out;

        for (int i = 0; i < 7; ++i)
            out.push_back ((root + steps[i]) % 12);

        return out;
    }

    double nearestInScale (double midi, const std::vector<int>& classes)
    {
        const int r = (int) std::lround (midi);
        double best = r, dist = 1.0e9;

        for (int k = r - 6; k <= r + 6; ++k)
            if (std::find (classes.begin(), classes.end(), ((k % 12) + 12) % 12) != classes.end()
                && std::abs (k - midi) < dist)
            {
                best = k;
                dist = std::abs (k - midi);
            }

        return best;
    }

    double targetOf (const Edit& e, const std::vector<int>& classes)
    {
        const double t = e.center + e.shift;
        return e.snap > 0.0 ? t + e.snap * (nearestInScale (t, classes) - t) : t;
    }

    std::vector<float> shiftCurve (const Curve& c, const std::vector<Edit>& edits, const std::vector<int>& classes)
    {
        std::vector<float> raw (c.midi.size(), 0.0f);

        for (auto& e : edits)
        {
            const double move = targetOf (e, classes) - e.center;
            const auto a = (size_t) juce::jmax (0L, (long) std::ceil (e.start / c.hop));
            const auto b = (size_t) juce::jmin ((long) raw.size(), (long) std::ceil (e.end / c.hop));

            for (auto k = a; k < b; ++k)
            {
                const double m = c.midi[k];
                raw[k] = (float) (move + (m > 0.0 ? (e.center - m) * e.flatten : 0.0));
            }
        }

        // Moving average over 5 frames (25 ms)
        std::vector<float> out (raw.size(), 0.0f);

        for (size_t k = 0; k < raw.size(); ++k)
        {
            double sum = 0.0;
            int cnt = 0;

            for (long j = (long) k - 2; j <= (long) k + 2; ++j)
                if (j >= 0 && j < (long) raw.size())
                {
                    sum += raw[(size_t) j];
                    ++cnt;
                }

            out[k] = (float) (sum / cnt);
        }

        return out;
    }

    juce::String render (juce::AudioFormatReader& source, const Curve& c, const std::vector<float>& shift, const juce::File& dest)
    {
       #if ! UNIDAW_WITH_RUBBERBAND
        juce::ignoreUnused (source, c, shift, dest);
        return juce::String::fromUTF8 ("unidaw was built without Rubberband — run tools/fetch_ml.sh, then rebuild (bash tests/run.sh)");
       #else
        using RB = RubberBand::RubberBandStretcher;
        const int ch = (int) juce::jlimit (1u, 2u, source.numChannels);
        const auto n = (int) source.lengthInSamples;
        const double sr = source.sampleRate;

        if (n <= 0 || sr <= 0.0)
            return "empty audio file";

        juce::AudioBuffer<float> in (ch, n), out (ch, n);
        source.read (&in, 0, n, 0, true, ch > 1);
        out.clear();

        RB rb ((size_t) sr, (size_t) ch,
               RB::OptionProcessRealTime | RB::OptionEngineFiner | RB::OptionFormantPreserved
                   | RB::OptionPitchHighConsistency | RB::OptionChannelsTogether,
               1.0, 1.0);
        constexpr int block = 256;
        rb.setMaxProcessSize (block);

        auto semis = [&] (double t)
        {
            const double x = t / c.hop;
            const auto i = (long) std::floor (x);

            if (i < 0 || i + 1 >= (long) shift.size())
                return 0.0;

            const double f = x - (double) i;
            return (1.0 - f) * shift[(size_t) i] + f * shift[(size_t) i + 1];
        };

        // The pitch scale acts on the samples that come out next, and those are
        // behind the input just fed by the start pad plus the start delay
        const auto behind = (long) (rb.getPreferredStartPad() + rb.getStartDelay());
        auto setScaleAt = [&] (long fed) { rb.setPitchScale (std::pow (2.0, semis ((double) (fed - behind) / sr) / 12.0)); };

        long skip = (long) rb.getStartDelay();
        int written = 0;
        juce::AudioBuffer<float> tmp (ch, block), zeros (ch, block);
        zeros.clear();

        auto drain = [&]
        {
            for (int avail = rb.available(); avail > 0; avail = rb.available())
            {
                const int m = juce::jmin (avail, block);
                rb.retrieve (tmp.getArrayOfWritePointers(), (size_t) m);

                for (int i = 0; i < m; ++i)
                {
                    if (skip > 0) { --skip; continue; }
                    if (written >= n) break;

                    for (int k = 0; k < ch; ++k)
                        out.setSample (k, written, tmp.getSample (k, i));

                    ++written;
                }
            }
        };

        // Silence before the start (latency of the stretcher)
        for (auto pad = (long) rb.getPreferredStartPad(); pad > 0; pad -= block)
        {
            rb.process (zeros.getArrayOfReadPointers(), (size_t) juce::jmin ((long) block, pad), false);
            drain();
        }

        const float* ptrs[2] = {};

        for (int pos = 0; pos < n; pos += block)
        {
            const int m = juce::jmin (block, n - pos);
            setScaleAt (pos + m);

            for (int k = 0; k < ch; ++k)
                ptrs[k] = in.getReadPointer (k, pos);

            rb.process (ptrs, (size_t) m, false);
            drain();
        }

        // Silence after the end until the delayed tail is out; the curve goes on
        // for it
        long fed = n;

        for (int guard = 0; written < n && guard < 2000; ++guard)
        {
            fed += block;
            setScaleAt (fed);
            rb.process (zeros.getArrayOfReadPointers(), (size_t) block, false);
            drain();
        }

        dest.deleteFile();
        std::unique_ptr<juce::AudioFormatWriter> w (juce::WavAudioFormat().createWriterFor (
            new juce::FileOutputStream (dest), sr, (unsigned int) ch, 32, {}, 0));

        if (w == nullptr || ! w->writeFromAudioSampleBuffer (out, 0, n))
            return "cannot write " + dest.getFullPathName();

        return {};
       #endif
    }
}
