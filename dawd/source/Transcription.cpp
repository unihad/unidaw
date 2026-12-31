#include "Transcription.h"
#include "Progress.h"
#include "Resources.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <queue>

#if UNIDAW_WITH_ONNX
 #include <onnxruntime_cxx_api.h>
#endif

namespace dawd::transcription
{
    namespace
    {
        // basic-pitch: 2 s windows at 22050 Hz, FFT hop 256, 30 frames
        // overlap, 172 frames and 88 pitches (MIDI 21..108) per window
        constexpr double sampleRate = 22050.0;
        constexpr int fftHop = 256, windowSamples = 22050 * 2 - fftHop;   // 43844
        constexpr int overlapFrames = 30, overlapLen = overlapFrames * fftHop;
        constexpr int hopSize = windowSamples - overlapLen;
        constexpr int framesPerWindow = 172, pitches = 88, midiOffset = 21;
        constexpr int annotFps = 86;   // int (22050 / 256) as in basic-pitch
        constexpr int energyTol = 11;

        juce::File modelFile()
        {
            return resourceDir ("models").getChildFile ("basic-pitch.onnx");
        }

        using Matrix = std::vector<std::array<float, pitches>>;

        // Frame -> seconds like basic-pitch (model_frames_to_time): the
        // window correction compensates for the not quite 172 frames per window
        double frameTime (int frame)
        {
            const double windowOffset = (double) fftHop / sampleRate * (framesPerWindow - (double) windowSamples / fftHop) + 0.0018;
            return frame * fftHop / sampleRate - windowOffset * std::floor ((double) frame / framesPerWindow);
        }

        // Add onsets from the rise of the note activation (n_diff = 2)
        Matrix inferOnsets (const Matrix& onsets, const Matrix& frames)
        {
            const size_t n = frames.size();
            Matrix diff (n);
            float maxDiff = 0.0f, maxOnset = 0.0f;

            for (size_t t = 0; t < n; ++t)
                for (int p = 0; p < pitches; ++p)
                {
                    float d = 1e9f;

                    for (size_t k = 1; k <= 2; ++k)
                        d = std::min (d, frames[t][(size_t) p] - (t >= k ? frames[t - k][(size_t) p] : 0.0f));

                    diff[t][(size_t) p] = t < 2 ? 0.0f : std::max (0.0f, d);
                    maxDiff = std::max (maxDiff, diff[t][(size_t) p]);
                    maxOnset = std::max (maxOnset, onsets[t][(size_t) p]);
                }

            Matrix out (n);

            for (size_t t = 0; t < n; ++t)
                for (int p = 0; p < pitches; ++p)
                    out[t][(size_t) p] = std::max (onsets[t][(size_t) p],
                                                   maxDiff > 0.0f ? maxOnset * diff[t][(size_t) p] / maxDiff : 0.0f);

            return out;
        }

        // Port of basic-pitch output_to_notes_polyphonic: follow notes forward
        // from the onset peaks as long as the activation holds;
        // then (Melodia trick) remaining energy without onset as notes
        std::vector<Note> notesFrom (const Matrix& frames, Matrix onsets, const Options& o)
        {
            const int n = (int) frames.size();
            const int minLen = (int) std::round (o.minNoteMs / 1000.0 * (sampleRate / fftHop));
            std::vector<Note> notes;

            if (n < 3)
                return notes;

            onsets = inferOnsets (onsets, frames);
            Matrix energy = frames;

            struct Onset { int t, p; };
            std::vector<Onset> starts;

            for (int t = 1; t + 1 < n; ++t)
                for (int p = 0; p < pitches; ++p)
                {
                    auto v = onsets[(size_t) t][(size_t) p];

                    if (v >= o.onsetThreshold && v > onsets[(size_t) t - 1][(size_t) p] && v > onsets[(size_t) t + 1][(size_t) p])
                        starts.push_back ({ t, p });
                }

            // backwards in time (like np.where(...)[::-1])
            std::reverse (starts.begin(), starts.end());
            std::vector<std::array<int, 3>> spans;

            auto add = [&] (int s, int e, int p)
            {
                double sum = 0.0;

                for (int t = s; t < e; ++t)
                    sum += frames[(size_t) t][(size_t) p];

                notes.push_back ({ frameTime (s), frameTime (e), p + midiOffset, e > s ? sum / (e - s) : 0.0 });
            };

            auto clear = [&] (int t, int p)
            {
                energy[(size_t) t][(size_t) p] = 0.0f;

                if (p + 1 < pitches) energy[(size_t) t][(size_t) p + 1] = 0.0f;
                if (p > 0) energy[(size_t) t][(size_t) p - 1] = 0.0f;
            };

            // Delete neighbours (p +- 1) of the notes of a group of simultaneous onsets
            // (up to 2 frames, 23 ms) only after the group
            auto clearSpans = [&]
            {
                for (auto& sp : spans)
                    for (int t = sp[0]; t < sp[1]; ++t)
                        clear (t, sp[2]);

                spans.clear();
            };

            int groupT = -1;

            for (auto& st : starts)
            {
                if (groupT - st.t > 2)
                    clearSpans();

                if (spans.empty())
                    groupT = st.t;

                if (st.t >= n - 1)
                    continue;

                int i = st.t + 1, k = 0;

                while (i < n - 1 && k < energyTol)
                {
                    k = energy[(size_t) i][(size_t) st.p] < o.frameThreshold ? k + 1 : 0;
                    ++i;
                }

                i -= k;

                if (i - st.t <= minLen)
                    continue;

                // Here only consume the own pitch: basic-pitch also deletes
                // p +- 1, a tone one semitone next to a decaying note
                // thus lost its onset (the decaying note restarts at the same
                // moment; 72 -> 71 came only at the next onset).
                // The neighbours only after the group: for onsets in
                // other frames they stay deleted as before, otherwise
                // the semitone in a glide (65 -> 66 -> 67) becomes a note of its own
                for (int t = st.t; t < i; ++t)
                    energy[(size_t) t][(size_t) st.p] = 0.0f;

                spans.push_back ({ st.t, i, st.p });
                add (st.t, i, st.p);
            }

            clearSpans();

            if (o.melodiaTrick)
            {
                // The loudest cell left, the first one of equal ones. Searching all
                // frames for every note took most of the time of a long file;
                // the energy only falls, so the maximum noted per frame is at
                // most too high and is counted again when its turn comes
                const double floor = juce::jmax (0.0, o.frameThreshold);
                struct Row { float top; int t; };
                auto later = [] (const Row& a, const Row& b) { return a.top < b.top || (! (b.top < a.top) && a.t > b.t); };
                auto topOf = [&] (int t) { return *std::max_element (energy[(size_t) t].begin(), energy[(size_t) t].end()); };
                std::priority_queue<Row, std::vector<Row>, decltype (later)> rows (later);

                for (int t = 0; t < n; ++t)
                    if (const float top = topOf (t); top > floor)
                        rows.push ({ top, t });

                while (! rows.empty())
                {
                    progress::check();
                    const auto [noted, bt] = rows.top();
                    const float best = topOf (bt);
                    rows.pop();

                    if (best < noted)
                    {
                        if (best > floor)
                            rows.push ({ best, bt });

                        continue;
                    }

                    const auto& row = energy[(size_t) bt];
                    const int bp = (int) (std::max_element (row.begin(), row.end()) - row.begin());
                    rows.push ({ best, bt });   // the same frame may hold another note

                    energy[(size_t) bt][(size_t) bp] = 0.0f;

                    int i = bt + 1, k = 0;

                    while (i < n - 1 && k < energyTol)
                    {
                        k = energy[(size_t) i][(size_t) bp] < o.frameThreshold ? k + 1 : 0;
                        clear (i, bp);
                        ++i;
                    }

                    const int end = i - 1 - k;
                    i = bt - 1;
                    k = 0;

                    while (i > 0 && k < energyTol)
                    {
                        k = energy[(size_t) i][(size_t) bp] < o.frameThreshold ? k + 1 : 0;
                        clear (i, bp);
                        --i;
                    }

                    const int start = i + 1 + k;

                    if (end - start <= minLen)
                        continue;

                    add (start, end, bp);
                }
            }

            std::sort (notes.begin(), notes.end(), [] (auto& a, auto& b) { return a.start < b.start || (a.start == b.start && a.pitch < b.pitch); });
            return notes;
        }

       #if UNIDAW_WITH_ONNX
        Ort::Env& env()
        {
            static Ort::Env e (ORT_LOGGING_LEVEL_WARNING, "dawd");
            return e;
        }

        // Created once, thread-safe (static init): compareReference transcribes
        // on the job thread while other ops can on the message thread;
        // Run on one session is thread-safe in ONNX Runtime
        Ort::Session& session()
        {
            static Ort::Session s = []
            {
                Ort::SessionOptions so;
                so.SetIntraOpNumThreads (2);
                return Ort::Session (env(), modelFile().getFullPathName().toRawUTF8(), so);
            }();

            return s;
        }
       #endif
    }

    juce::String available()
    {
       #if UNIDAW_WITH_ONNX
        if (! modelFile().existsAsFile())
            return "basic-pitch model missing (" + modelFile().getFullPathName() + juce::String::fromUTF8 (") — run unidaw-fetch-models (AppImage: fetch-models; source tree: tools/fetch_ml.sh)");

        return {};
       #else
        return juce::String::fromUTF8 ("unidaw was built without ONNX Runtime — run tools/fetch_ml.sh, then rebuild (bash tests/run.sh)");
       #endif
    }

    std::vector<std::vector<float>> loadResampled (juce::AudioFormatReader& reader, juce::int64 start, juce::int64 length,
                                                   double targetRate, int channels)
    {
        std::vector<std::vector<float>> out ((size_t) channels);
        length = juce::jmin (length, reader.lengthInSamples - start);

        if (length <= 0 || reader.sampleRate <= 0.0)
            return out;

        const int chans = (int) juce::jmax (1u, reader.numChannels);
        constexpr int block = 1 << 16;
        juce::AudioBuffer<float> buf (juce::jmax (2, chans), block);

        for (auto& c : out)
            c.reserve ((size_t) length);

        for (juce::int64 pos = 0; pos < length; pos += block)
        {
            progress::at (0.6 * (double) pos / (double) length);
            auto n = (int) juce::jmin ((juce::int64) block, length - pos);
            buf.clear();
            reader.read (&buf, 0, n, start + pos, true, true);   // Mono fills both channels

            for (int i = 0; i < n; ++i)
            {
                if (channels == 1)
                {
                    float s = 0.0f;

                    for (int c = 0; c < chans; ++c)
                        s += buf.getSample (c, i);

                    out[0].push_back (s / chans);
                }
                else
                    for (int c = 0; c < channels; ++c)
                        out[(size_t) c].push_back (buf.getSample (c, i));
            }
        }

        if (std::abs (reader.sampleRate - targetRate) < 0.5)
            return out;

        const double ratio = reader.sampleRate / targetRate;

        for (auto& ch : out)
        {
            progress::at (0.6 + 0.4 * (double) (&ch - out.data()) / (double) out.size());

            // Low-pass before downsampling (4th order, 0.45 * target rate)
            if (reader.sampleRate > targetRate)
                for (int pass = 0; pass < 2; ++pass)
                {
                    juce::IIRFilter lp;
                    lp.setCoefficients (juce::IIRCoefficients::makeLowPass (reader.sampleRate, 0.45 * targetRate));
                    lp.processSamples (ch.data(), (int) ch.size());
                }

            std::vector<float> res ((size_t) ((double) ch.size() / ratio));
            juce::LagrangeInterpolator interp;
            interp.process (ratio, ch.data(), res.data(), (int) res.size(), (int) ch.size(), 0);
            ch = std::move (res);
        }

        return out;
    }

    std::vector<float> loadMono22k (juce::AudioFormatReader& reader, juce::int64 start, juce::int64 length)
    {
        auto ch = loadResampled (reader, start, length, sampleRate, 1);
        return ch.empty() ? std::vector<float>() : std::move (ch[0]);
    }

    std::vector<Note> transcribe (const std::vector<float>& audio, const Options& options, juce::String& error,
                                  Contour* contour, const std::function<bool (double)>& progress)
    {
        if ((error = available()).isNotEmpty())
            return {};

       #if UNIDAW_WITH_ONNX
        try
        {
            // At the front half an overlap of silence, then windows at distance hopSize
            std::vector<float> padded ((size_t) (overlapLen / 2), 0.0f);
            padded.insert (padded.end(), audio.begin(), audio.end());

            Matrix noteAct, onsetAct;
            auto mem = Ort::MemoryInfo::CreateCpu (OrtArenaAllocator, OrtMemTypeDefault);
            const char* inNames[] = { "serving_default_input_2:0" };
            const char* outNames[] = { "StatefulPartitionedCall:1", "StatefulPartitionedCall:2", "StatefulPartitionedCall:0" };   // note, onset, contour
            const size_t numOuts = contour != nullptr ? 3 : 2;
            const std::array<int64_t, 3> shape { 1, windowSamples, 1 };
            std::vector<float> window ((size_t) windowSamples);
            const int keep0 = overlapFrames / 2, keep1 = framesPerWindow - overlapFrames / 2;

            for (size_t i = 0; i < padded.size(); i += (size_t) hopSize)
            {
                progress::at (0.95 * (double) i / (double) padded.size());

                if (progress && ! progress ((double) i / (double) padded.size()))
                {
                    error = "cancelled";
                    return {};
                }

                std::fill (window.begin(), window.end(), 0.0f);
                std::copy_n (padded.begin() + (long) i, std::min ((size_t) windowSamples, padded.size() - i), window.begin());

                auto input = Ort::Value::CreateTensor<float> (mem, window.data(), window.size(), shape.data(), shape.size());
                auto outs = session().Run (Ort::RunOptions { nullptr }, inNames, &input, 1, outNames, numOuts);
                const float* note = outs[0].GetTensorData<float>();
                const float* onset = outs[1].GetTensorData<float>();
                const float* cont = numOuts > 2 ? outs[2].GetTensorData<float>() : nullptr;

                if (cont != nullptr && outs[2].GetTensorTypeAndShapeInfo().GetShape().back() != Contour::bins)
                    throw Ort::Exception ("unexpected contour shape", ORT_FAIL);

                for (int f = keep0; f < keep1; ++f)
                {
                    std::array<float, pitches> nr {}, orow {};

                    for (int p = 0; p < pitches; ++p)
                    {
                        nr[(size_t) p] = note[f * pitches + p];
                        orow[(size_t) p] = onset[f * pitches + p];
                    }

                    noteAct.push_back (nr);
                    onsetAct.push_back (orow);

                    if (cont != nullptr)
                    {
                        std::array<float, Contour::bins> crow {};
                        std::copy_n (cont + f * Contour::bins, Contour::bins, crow.begin());
                        contour->frames.push_back (crow);
                    }
                }
            }

            const auto frames = (size_t) std::floor ((double) audio.size() * annotFps / sampleRate);
            noteAct.resize (std::min (noteAct.size(), frames));
            onsetAct.resize (noteAct.size());

            if (contour != nullptr)
            {
                contour->frames.resize (noteAct.size());
                contour->times.clear();

                for (size_t t = 0; t < contour->frames.size(); ++t)
                    contour->times.push_back (frameTime ((int) t));
            }

            // Mute pitches outside the range
            for (size_t t = 0; t < noteAct.size(); ++t)
                for (int p = 0; p < pitches; ++p)
                    if (p + midiOffset < options.minPitch || p + midiOffset > options.maxPitch)
                        noteAct[t][(size_t) p] = onsetAct[t][(size_t) p] = 0.0f;

            return notesFrom (noteAct, onsetAct, options);
        }
        catch (const Ort::Exception& e)
        {
            error = juce::String ("transcription failed: ") + e.what();
            return {};
        }
       #else
        juce::ignoreUnused (audio, options);
        return {};
       #endif
    }
}
