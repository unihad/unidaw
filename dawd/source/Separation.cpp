#include "Separation.h"
#include "Resources.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#if JUCE_LINUX
 #include <malloc.h>
#endif

#if UNIDAW_WITH_ONNX
 #include <onnxruntime_cxx_api.h>
#endif

namespace dawd::separation
{
    namespace
    {
        // Per model: segment, step and crossfade. SCNet: 11 s,
        // 25 % overlap, ramp over the whole overlap; mega53: 10 s,
        // half overlap, crossfade over one tenth (MSST demix)
        struct Layout { int segment, stride, fade; size_t count; };

        Layout layoutOf (int stems)
        {
            if (stems == 53)
                return { 441000, 220500, 44100, classNames53.size() };

            return { 485100, 485100 - 485100 / 4, 485100 / 4, stemNames.size() };
        }

        juce::File modelFile (int stems)
        {
            const char* name = stems == 53 ? "mega53.onnx" : "scnet.onnx";
            return resourceDir ("models").getChildFile (name);
        }

       #if UNIDAW_WITH_ONNX
        // A session only for the duration of one separation, without memory arena:
        // with permanent sessions and arena, dawd kept 8.7 GB (HT-Demucs, used then) forever after the first separation —
        // suite and test instances filled the machine (2026-10-19). Loading
        // costs ~3 s per separation (mega53: below). One job after the other, so that two
        // models are never in memory at the same time.
        Ort::Env& env()
        {
            static Ort::Env e (ORT_LOGGING_LEVEL_WARNING, "dawd-separation");
            return e;
        }

        std::mutex& runLock()
        {
            static std::mutex m;
            return m;
        }

        // A model on its way into memory, on a thread of its own. ONNX Runtime
        // cannot be stopped there (mega53: 50,000 nodes, about 50 s on one core,
        // measured 2026-12-30; its load cancellation flag is not looked at in
        // that time). So a cancelled separation leaves at once and the
        // loading goes on: the next separation with this model takes it over,
        // without one the thread frees the session at the end.
        struct Loading
        {
            std::mutex m;
            std::condition_variable ended;
            bool finished = false, wanted = true;
            std::unique_ptr<Ort::Session> session;
            std::exception_ptr error;
        };

        std::atomic<int> loadingNow { 0 };

        // unidaw quits while a model is still loading: end the process before
        // the static objects go that the loading thread uses. Registered
        // after them (env()), so it runs first; main() has cleaned up by then
        void leaveWhileLoading (int status, void*)
        {
            if (loadingNow == 0)
                return;

            std::cout.flush();
            std::cerr.flush();
            std::_Exit (status);
        }

        std::shared_ptr<Loading> startLoading (int stems)
        {
            auto& ortEnv = env();
            [[maybe_unused]] static const int registered = on_exit (leaveWhileLoading, nullptr);
            auto l = std::make_shared<Loading>();
            ++loadingNow;

            std::thread ([l, stems, &ortEnv, path = modelFile (stems).getFullPathName().toStdString()]
            {
                std::unique_ptr<Ort::Session> session;
                std::exception_ptr error;

                try
                {
                    Ort::SessionOptions so;
                    so.SetIntraOpNumThreads (juce::jmax (1, juce::SystemStats::getNumCpus() - 1));
                    // mega53: optimizing cost 2 min of loading per job and
                    // did not make the run faster (measured 2026-10-21)
                    // (SCNet: optimized, loads in about 3 s)
                    so.SetGraphOptimizationLevel (stems == 53 ? GraphOptimizationLevel::ORT_DISABLE_ALL : GraphOptimizationLevel::ORT_ENABLE_ALL);
                    so.DisableCpuMemArena();
                    so.DisableMemPattern();
                    session = std::make_unique<Ort::Session> (ortEnv, path.c_str(), so);
                }
                catch (...)
                {
                    error = std::current_exception();
                }

                {
                    const std::lock_guard<std::mutex> lock (l->m);
                    l->finished = true;

                    if (l->wanted)
                    {
                        l->session = std::move (session);
                        l->error = error;
                    }
                }

                l->ended.notify_one();

                if (session != nullptr)
                {
                    session.reset();
                   #if JUCE_LINUX
                    malloc_trim (0);
                   #endif
                }

                --loadingNow;
            }).detach();

            return l;
        }

        // nullptr = cancelled while loading. Only under runLock()
        std::unique_ptr<Ort::Session> openSession (int stems, const std::function<bool()>& progress)
        {
            static std::map<int, std::shared_ptr<Loading>> left;   // by cancelled separations
            auto l = std::exchange (left[stems], nullptr);

            if (l != nullptr)
            {
                std::unique_lock<std::mutex> lock (l->m);
                l->wanted = true;
                const bool freed = l->finished;
                lock.unlock();

                if (freed)
                    l = nullptr;
            }

            if (l == nullptr)
                l = startLoading (stems);

            std::unique_lock<std::mutex> lock (l->m);

            while (! l->ended.wait_for (lock, std::chrono::milliseconds (100), [&] { return l->finished; }))
                if (! progress())
                {
                    l->wanted = false;
                    left[stems] = l;
                    return nullptr;
                }

            if (l->error != nullptr)
                std::rethrow_exception (l->error);

            return std::move (l->session);
        }

        // One segment (up to a minute under load) that a cancel ends: meanwhile
        // another thread asks progress ten times a second, and ONNX Runtime
        // stops at the next node. false = cancelled
        bool runSegment (Ort::Session& session, const Ort::Value& in, std::vector<Ort::Value>& res, const std::function<bool()>& progress)
        {
            const char* inNames[] = { "mix" };
            const char* outNames[] = { "stems" };
            Ort::RunOptions options;
            std::mutex m;
            std::condition_variable ended;
            bool finished = false, cancelled = false;

            std::thread watch ([&]
            {
                std::unique_lock<std::mutex> lock (m);

                while (! ended.wait_for (lock, std::chrono::milliseconds (100), [&] { return finished; }))
                    if (! progress())
                    {
                        cancelled = true;
                        options.SetTerminate();
                        return;
                    }
            });

            std::exception_ptr error;

            try
            {
                res = session.Run (options, inNames, &in, 1, outNames, 1);
            }
            catch (...)
            {
                error = std::current_exception();
            }

            {
                const std::lock_guard<std::mutex> lock (m);
                finished = true;
            }

            ended.notify_one();
            watch.join();

            if (error != nullptr && ! cancelled)
                std::rethrow_exception (error);

            return ! cancelled;
        }
       #endif

        // One channel: per time and frequency the loudest of the candidates
        // (Hann 4096, hop 1024, window on both sides)
        std::vector<float> loudestOf (const std::vector<const std::vector<float>*>& candidates)
        {
            constexpr int order = 12, size = 1 << order, hop = size / 4;
            const auto length = (int) candidates.front()->size();
            juce::dsp::FFT fft (order);
            std::vector<float> window ((size_t) size), out ((size_t) length, 0.0f), weight ((size_t) length, 0.0f),
                               best ((size_t) size * 2), frame ((size_t) size * 2);

            for (int i = 0; i < size; ++i)
                window[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) size);

            for (int start = hop - size; start < length; start += hop)
            {
                const int from = std::max (0, -start), to = std::min (size, length - start);
                std::fill (best.begin(), best.end(), 0.0f);

                for (auto* c : candidates)
                {
                    std::fill (frame.begin(), frame.end(), 0.0f);

                    for (int i = from; i < to; ++i)
                        frame[(size_t) i] = (*c)[(size_t) (start + i)] * window[(size_t) i];

                    fft.performRealOnlyForwardTransform (frame.data());

                    for (size_t b = 0; b < (size_t) size * 2; b += 2)
                        if (std::hypot (frame[b], frame[b + 1]) > std::hypot (best[b], best[b + 1]))
                            best[b] = frame[b], best[b + 1] = frame[b + 1];
                }

                fft.performRealOnlyInverseTransform (best.data());

                for (int i = from; i < to; ++i)
                {
                    out[(size_t) (start + i)] += best[(size_t) i] * window[(size_t) i];
                    weight[(size_t) (start + i)] += window[(size_t) i] * window[(size_t) i];
                }
            }

            for (size_t i = 0; i < out.size(); ++i)
                out[i] /= std::max (weight[i], 1e-6f);

            return out;
        }

        size_t classIndex (const char* name)
        {
            return (size_t) std::distance (classNames53.begin(), std::find_if (classNames53.begin(), classNames53.end(),
                                                                               [name] (const char* c) { return juce::String (c) == name; }));
        }
    }

    juce::String available (int stems)
    {
       #if UNIDAW_WITH_ONNX
        if (stems == 53 && ! modelFile (stems).existsAsFile())
            return juce::String::fromUTF8 ("53-class model missing (") + modelFile (stems).getFullPathName()
                   + juce::String::fromUTF8 (") — run unidaw-fetch-models --mega53, 1.4 GB (AppImage: fetch-models --mega53; source tree: MEGA53=1 tools/fetch_ml.sh)");

        if (! modelFile (stems).existsAsFile())
            return juce::String::fromUTF8 ("SCNet 4-stem model missing (")
                   + modelFile (stems).getFullPathName() + juce::String::fromUTF8 (") — run unidaw-fetch-models (AppImage: fetch-models; source tree: tools/fetch_ml.sh)");

        return {};
       #else
        juce::ignoreUnused (stems);
        return juce::String::fromUTF8 ("unidaw was built without ONNX Runtime — run tools/fetch_ml.sh, then rebuild (bash tests/run.sh)");
       #endif
    }

    bool separate (const std::vector<float>& left, const std::vector<float>& right, int stems, Stems& out,
                   const std::function<bool (double)>& progress, juce::String& error, const std::vector<bool>& keep)
    {
        if ((error = available (stems)).isNotEmpty())
            return false;

       #if UNIDAW_WITH_ONNX
        try
        {
            const auto [segment, stride, fade, count] = layoutOf (stems);
            const size_t total = left.size();
            // mega53 and SCNet (36 and about 40 s per segment): only as many segments as needed
            // until the end is covered
            const size_t chunks = 1 + (total > (size_t) segment ? (total - (size_t) segment + (size_t) stride - 1) / (size_t) stride : 0);
            auto kept = [&keep] (size_t s) { return keep.empty() || (s < keep.size() && keep[s]); };

            out.assign (count, {});

            for (size_t s = 0; s < count; ++s)
                if (kept (s))
                    for (auto& ch : out[s])
                        ch.assign (total, 0.0f);

            std::vector<float> weight (total, 0.0f), window ((size_t) segment, 1.0f);

            for (int i = 0; i < fade; ++i)
            {
                auto f = (float) i / (float) (fade - 1);
                window[(size_t) i] = f;
                window[(size_t) (segment - 1 - i)] = f;
            }

            // After the separation give the memory back to the system (glibc
            // otherwise kept ~4 GB); the guard runs after the end of the session
            const juce::ScopeGuard trim { []
            {
               #if JUCE_LINUX
                malloc_trim (0);
               #endif
            } };
            const std::lock_guard<std::mutex> one (runLock());
            auto sess = openSession (stems, [&] { return progress (0.0); });

            if (sess == nullptr)
            {
                error = "cancelled";
                return false;
            }

            auto mem = Ort::MemoryInfo::CreateCpu (OrtDeviceAllocator, OrtMemTypeDefault);
            const std::array<int64_t, 3> shape { 1, 2, segment };
            std::vector<float> input (2 * (size_t) segment);

            for (size_t c = 0; c < chunks; ++c)
            {
                auto goOn = [&] { return progress ((double) c / (double) chunks); };

                if (! goOn())
                {
                    error = "cancelled";
                    return false;
                }

                const size_t start = c * (size_t) stride;
                const size_t len = std::min ((size_t) segment, total - std::min (total, start));
                std::fill (input.begin(), input.end(), 0.0f);
                std::copy_n (left.begin() + (long) start, len, input.begin());
                std::copy_n (right.begin() + (long) start, len, input.begin() + segment);

                auto in = Ort::Value::CreateTensor<float> (mem, input.data(), input.size(), shape.data(), shape.size());
                std::vector<Ort::Value> res;

                if (! runSegment (*sess, in, res, goOn))
                {
                    error = "cancelled";
                    return false;
                }

                const float* data = res[0].GetTensorData<float>();   // (1, 4/53, 2, segment)

                for (size_t s = 0; s < count; ++s)
                    for (size_t ch = 0; ch < 2 && kept (s); ++ch)
                    {
                        const float* src = data + (s * 2 + ch) * (size_t) segment;
                        auto& dst = out[s][ch];

                        for (size_t i = 0; i < len; ++i)
                            dst[start + i] += src[i] * window[i];
                    }

                for (size_t i = 0; i < len; ++i)
                    weight[start + i] += window[i];
            }

            for (auto& stem : out)
                for (auto& ch : stem)
                    for (size_t i = 0; i < ch.size(); ++i)   // empty = do not keep
                        ch[i] /= std::max (weight[i], 1e-8f);

            progress (1.0);
            return true;
        }
        catch (const Ort::Exception& e)
        {
            error = juce::String ("separation failed: ") + e.what();
            return false;
        }
       #else
        juce::ignoreUnused (left, right, stems, out, progress, keep);
        return false;
       #endif
    }

    bool separateSong (const std::vector<float>& left, const std::vector<float>& right, Stems& out,
                       const std::function<bool (double)>& progress, juce::String& error)
    {
        const std::array<size_t, 5> kit { classIndex ("drums"), classIndex ("kick"), classIndex ("snare"), classIndex ("hh"), classIndex ("toms") };
        const std::array<size_t, 4> single { classIndex ("bass"), classIndex ("vocal"), classIndex ("guitar"), classIndex ("keys") };
        std::vector<bool> keep (classNames53.size());

        for (auto c : kit)
            keep[c] = true;

        for (auto c : single)
            keep[c] = true;

        Stems classes;

        if (! separate (left, right, 53, classes, progress, error, keep))
            return false;

        out.assign (stemNamesSong.size(), {});

        for (size_t ch = 0; ch < 2; ++ch)
        {
            std::vector<const std::vector<float>*> parts;

            for (auto c : kit)
                parts.push_back (&classes[c][ch]);

            out[0][ch] = loudestOf (parts);

            for (size_t s = 0; s < single.size(); ++s)
                out[s + 1][ch] = std::move (classes[single[s]][ch]);

            auto& rest = out.back()[ch];
            rest = ch == 0 ? left : right;

            for (size_t s = 0; s + 1 < out.size(); ++s)
                for (size_t i = 0; i < rest.size(); ++i)
                    rest[i] -= out[s][ch][i];
        }

        return true;
    }
}
