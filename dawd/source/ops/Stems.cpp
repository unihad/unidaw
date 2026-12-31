#include "Ops.h"
#include "AnalysisSource.h"
#include "../DrumKitSeparation.h"
#include "../Origins.h"
#include "../Routing.h"
#include "../Separation.h"
#include "../Transcription.h"

#include <juce_dsp/juce_dsp.h>
#include <numeric>

// Stem separation as a background job (family processing): separateStems
// starts it, jobStatus reads progress and result. The stems land as
// WAV in media/stems/ of the project (mix source or insertSection); those of
// a file as analysis material under <config>/stems/ (reused) or in
// dir; the result brings ready-made addClip commands for batch if
// insertSection was given.
namespace dawd
{
    namespace
    {
        bool writeWav (const juce::File& f, const std::array<std::vector<float>, 2>& ch, double rate)
        {
            f.deleteFile();
            std::unique_ptr<juce::AudioFormatWriter> w (juce::WavAudioFormat().createWriterFor (
                new juce::FileOutputStream (f), rate, 2, 24, {}, 0));

            if (w == nullptr)
                return false;

            const float* ptrs[] = { ch[0].data(), ch[1].data() };
            return w->writeFromFloatArrays (ptrs, 2, (int) ch[0].size());
        }

        // stems: "drumKit" — a drum stem into its five parts (DrumKitSeparation.h);
        // the number is the count of stems like the other models
        constexpr int drumKitModel = 5;

        // stems: 6 — six stems of a song from the 53-class model
        // (separation::separateSong)
        constexpr int songModel = 6;

        size_t stemCount (int model) { return (size_t) model; }

        // Models whose silent stems get no file but a line in silent.json
        bool skipsSilent (int model) { return model == 53 || model == drumKitModel || model == songModel; }

        // Analysis material of a file: <config>/stems/<file range> <model>/ —
        // a second call with the same file and the same range finds
        // the stems again; other etc. sound different per model, hence a
        // folder per model (no longer read: " 6s" and the ones without a
        // model, from before Mega 53 and SCNet)
        juce::File stemCacheDir (DawdContext& ctx, const juce::File& file, const juce::var& cmd, int model)
        {
            auto tag = file.getFileNameWithoutExtension();

            if (cmd.hasProperty ("start") || cmd.hasProperty ("end"))
                tag << " " << juce::String ((double) cmd.getProperty ("start", 0.0), 3) << "-"
                    << (cmd.hasProperty ("end") ? juce::String ((double) cmd.getProperty ("end", 0.0), 3) : juce::String ("end"));

            // A drum stem is called drums.wav for every song: the folder tells them apart
            if (model == drumKitModel)
                tag = file.getParentDirectory().getFileName() + " " + tag + " drumkit";
            else if (model == 53)
                tag << " 53";
            else if (model == songModel)
                tag << " 6 mega53";
            else
                tag << " scnet";

            return ctx.configDir.getChildFile ("stems").getChildFile (juce::File::createLegalFileName (tag));
        }

        // Name of stem s of a model (songModel: stemNamesSong)
        juce::String stemName (int model, size_t s)
        {
            if (model == drumKitModel)
                return drumkit::partNames[s];

            if (model == songModel)
                return separation::stemNamesSong[s];

            return model == 53 ? juce::String (separation::classNames53[s]) : juce::String (separation::stemNames[s]);
        }

        bool isClassName (const juce::String& n)
        {
            return std::find_if (separation::classNames53.begin(), separation::classNames53.end(),
                                 [&] (const char* c) { return n == c; }) != separation::classNames53.end();
        }

        // Mean power of a stem in dB (both channels)
        double stemDb (const std::array<std::vector<float>, 2>& ch)
        {
            double p = 0.0;
            size_t n = 0;

            for (auto& c : ch)
            {
                for (auto v : c)
                    p += (double) v * v;

                n += c.size();
            }

            return n > 0 && p > 0.0 ? 10.0 * std::log10 (p / (double) n) : -120.0;
        }

        // mega53 computes ~3.6 s per second of audio and needs ~10 GB
        constexpr double maxSeconds53 = 60.0;
        constexpr double silentDb53 = -70.0;   // quieter: class does not sound, no file

        juce::String tooLong53()
        {
            return "the 53-class model takes at most " + juce::String ((int) maxSeconds53)
                   + juce::String::fromUTF8 (" s per call (it runs ~3.6 s per second of audio) — give start/end or a section");
        }
    }

    // State of a job for the reply (also matchSound/tuneSound)
    juce::var jobVar (Job& j)
    {
        auto res = resultObj (true, { { "job", j.id }, { "kind", j.kind } });
        auto* o = res.getDynamicObject();
        const bool done = j.done;
        o->setProperty ("status", ! done ? "running" : (j.error.isEmpty() ? "done" : (j.cancel ? "cancelled" : "failed")));
        o->setProperty ("progress", std::round (j.progress.load() * 100.0) / 100.0);
        o->setProperty ("seconds", std::round ((juce::Time::getCurrentTime() - j.started).inSeconds()));

        // Jobs in steps (matchSound, tuneSound): render i of n for one bar per job
        if (j.steps > 0)
        {
            o->setProperty ("step", j.step.load());
            o->setProperty ("steps", j.steps.load());
        }

        if (done)
        {
            const std::lock_guard<std::mutex> sl (j.lock);

            if (j.error.isNotEmpty())
                o->setProperty ("error", j.error);

            if (auto* r = j.result.getDynamicObject())
                for (auto& p : r->getProperties())
                    o->setProperty (p.name, p.value);
        }

        return res;
    }

    namespace
    {
        void scheduleStep (DawdContext& ctx, std::weak_ptr<Job> weak)
        {
            juce::MessageManager::callAsync ([&ctx, weak]
            {
                auto job = weak.lock();

                if (job == nullptr || job->done || job->work == nullptr)
                    return;

                // Never inside a command that waits in a nested message loop
                // (loadPreset): it would return only after the job, and
                // finish() would change the song in the middle of it
                if (ctx.songOpDepth > 0 || ctx.addressDepth > 0)
                {
                    juce::Timer::callAfterDelay (5, [&ctx, weak] { scheduleStep (ctx, weak); });
                    return;
                }

                auto& w = static_cast<SteppedWork&> (*job->work);

                if (! job->cancel && w.step (ctx, *job))
                {
                    scheduleStep (ctx, weak);
                    return;
                }

                w.finish (ctx, *job);
                job->work = nullptr;   // free the throwaway edit and the plugin copy

                if (! job->onMessageThread)
                    return;   // handed over to a pool

                job->progress = 1.0;
                job->done = true;
            });
        }
    }

    // Job in steps on the message thread (matchSound, tuneSound, the render of
    // a long analysis)
    juce::var startSteppedJob (DawdContext& ctx, const juce::String& kind, std::shared_ptr<SteppedWork> work)
    {
        auto job = ctx.jobs->create (kind);
        job->onMessageThread = true;
        job->work = work;
        scheduleStep (ctx, job);
        return jobVar (*job);
    }

    // Source: file (+ start/end) or the mix (section, start/end, track) —
    // loaded in stereo at 44.1 kHz, then separated on the job thread.
    // stems = 4 or 6 (guitar and keys too, from the 53-class model) or a
    // selection by name (default all four; guitar/keys choose the
    // six stems, "piano" is the old name of keys) or "drumKit" (a drum stem into kick/snare/hihat/toms/cymbals), insertSection/insertStart for the addClip commands in
    // the result.
    juce::var opSeparateStems (DawdContext& ctx, const juce::var& cmd)
    {
        // Model and selection first: stems 6 came back as four stems without
        // a message in field test 1h
        juce::StringArray wanted;
        int model = 4;
        const auto stemsArg = cmd.getProperty ("stems", {});

        if (auto* list = stemsArg.getArray())
        {
            auto isStem6 = [] (const juce::String& n)
            {
                return n == "piano" || std::find_if (separation::stemNamesSong.begin(), separation::stemNamesSong.end(),
                                                     [&] (const char* c) { return n == c; }) != separation::stemNamesSong.end();
            };

            // A name that is only a class (synth, strings …) selects
            // the classes — then all names must be classes
            for (auto& s : *list)
                if (! isStem6 (s.toString()) && isClassName (s.toString()))
                    model = 53;

            for (auto& s : *list)
            {
                if (model == 53 ? ! isClassName (s.toString()) : ! isStem6 (s.toString()))
                    return resultObj (false, { { "error", model == 53
                        ? "unknown class " + s.toString() + juce::String::fromUTF8 (" — the 53-class model knows ") + juce::StringArray (separation::classNames53.data(), (int) separation::classNames53.size()).joinIntoString (", ")
                        : juce::String::fromUTF8 ("stems are drums, bass, other, vocals, guitar, keys (or classes of the 53-class model) — got ") + s.toString() } });

                const auto name = model != 53 && s.toString() == "piano" ? juce::String ("keys") : s.toString();
                wanted.addIfNotAlreadyThere (name);

                if (model != 53 && (name == "guitar" || name == "keys"))
                    model = songModel;
            }
        }
        else if (stemsArg.isInt() || stemsArg.isDouble() || stemsArg.isInt64())
        {
            model = (int) stemsArg;

            if ((double) stemsArg != 4.0 && (double) stemsArg != 6.0 && (double) stemsArg != 53.0)
                return resultObj (false, { { "error", "stems must be 4, 6, 53, \"drumKit\" or a list of stem names" } });
        }
        else if (stemsArg.toString() == "drumKit")
        {
            model = drumKitModel;

            for (auto* n : drumkit::partNames)
                wanted.add (n);
        }
        else if (! stemsArg.isVoid())
            return resultObj (false, { { "error", "stems must be 4, 6, 53, \"drumKit\" or a list of stem names" } });

        // Only one model computes six stems; naming it is allowed
        if (const auto modelArg = cmd.getProperty ("model", {}); ! modelArg.isVoid())
            if (modelArg.toString() != "mega53" || model != songModel)
                return resultObj (false, { { "error", "model is only \"mega53\", together with stems: 6 (drums, bass, vocals, guitar, keys, other)" } });

        if (wanted.isEmpty() && stemsArg.getArray() == nullptr)
        {
            if (model == 53)
                for (auto* n : separation::classNames53)
                    wanted.add (n);
            else if (model == songModel)
                for (auto* n : separation::stemNamesSong)
                    wanted.add (n);
            else
                for (auto* n : separation::stemNames)
                    wanted.add (n);
        }

        if (wanted.isEmpty())
            return resultObj (false, { { "error", "stems must not be empty" } });

        if (auto err = model == drumKitModel ? drumkit::available() : separation::available (model == songModel ? 53 : model); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        // A file can be separated without a project (field test 1e: after
        // treeClose, separateStems {file, dir} reported "no tree / no edit");
        // mix, section or track need tree and edit (guard text like the table)
        if (! cmd.hasProperty ("file") && (! ctx.tree.has_value() || ctx.edit == nullptr))
            return resultObj (false, { { "error", "no tree / no edit" } });

        // Load source (on the message thread — render and readers need the engine)
        std::vector<std::vector<float>> audio;
        juce::String baseName;
        double srcStart = 0.0;
        auto insertSection = cmd.getProperty ("insertSection", {}).toString();
        auto insertStart = (double) cmd.getProperty ("insertStart", 0.0);

        // Target: dir explicitly; stems of a file without insertSection are
        // analysis material and land outside any project under
        // <config>/stems/<file range>/ (field test 1d: they used to lie in the
        // rebuild project or in the project that was still open at start) —
        // there a second call finds them again (no new separation)
        juce::File dir;
        bool reuse = false;
        juce::StringArray stemInputs;   // origin of the stems (originsOf)

        if (cmd.hasProperty ("dir"))
        {
            dir = juce::File (cmd.getProperty ("dir", {}).toString());

            if (! juce::File::isAbsolutePath (cmd.getProperty ("dir", {}).toString()))
                return resultObj (false, { { "error", "dir must be an absolute path" } });
        }

        if (cmd.hasProperty ("file"))
        {
            auto file = juce::File (cmd.getProperty ("file", {}).toString());

            if (! file.existsAsFile())
                return resultObj (false, { { "error", "no such file: " + cmd.getProperty ("file", {}).toString() } });

            if (auto e = blockedFileError (ctx, file); e.isNotEmpty())
                return resultObj (false, { { "error", e } });

            stemInputs.add (file.getFullPathName());

            if (dir == juce::File() && insertSection.isEmpty())
            {
                dir = stemCacheDir (ctx, file, cmd, model);
                reuse = true;

                // 53 classes: silent ones are listed in silent.json instead of as a file
                auto silent = juce::JSON::parse (dir.getChildFile ("silent.json"));

                for (auto& w : wanted)
                    reuse = reuse && (dir.getChildFile (w + ".wav").existsAsFile()
                                      || (silent.getArray() != nullptr && silent.getArray()->contains (w)));
            }

            std::unique_ptr<juce::AudioFormatReader> reader (
                ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (file));

            if (reader == nullptr)
                return resultObj (false, { { "error", "cannot read audio file: " + file.getFileName() } });

            auto length = (double) reader->lengthInSamples / reader->sampleRate;
            srcStart = (double) cmd.getProperty ("start", 0.0);
            auto end = cmd.hasProperty ("end") ? (double) cmd.getProperty ("end", 0.0) : length;

            if (srcStart < 0.0 || end <= srcStart || end > length + 1e-3)
                return resultObj (false, { { "error", "need 0 <= start < end <= file length (" + juce::String (length, 3) + " s)" } });

            if (! reuse)
                audio = transcription::loadResampled (*reader, (juce::int64) (srcStart * reader->sampleRate),
                                                      (juce::int64) ((end - srcStart) * reader->sampleRate), separation::sampleRate, 2);
            else
                audio = { std::vector<float> ((size_t) ((end - srcStart) * separation::sampleRate)), {} };   // only for the length
            baseName = file.getFileNameWithoutExtension();
        }
        else
        {
            auto tmp = uniqueTempFile ("dawd-stems", ".wav");
            const juce::ScopeGuard removeTmp { [&] { tmp.deleteFile(); } };
            double s0 = 0.0, s1 = 0.0;
            int track = -1;

            if (auto err = renderMixRange (ctx, cmd, tmp, s0, s1, track); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            if (auto e = checkMixLicence (ctx, s0, s1, track, true); e.isNotEmpty())
                return resultObj (false, { { "error", e } });

            stemInputs = soundingOrigins (*ctx.edit, s0, s1, track);

            std::unique_ptr<juce::AudioFormatReader> reader (
                ctx.engine->getAudioFileFormatManager().getWavFormat()->createReaderFor (new juce::FileInputStream (tmp), true));

            if (reader == nullptr)
                return resultObj (false, { { "error", "cannot read render" } });

            audio = transcription::loadResampled (*reader, 0, reader->lengthInSamples, separation::sampleRate, 2);
            baseName = cmd.hasProperty ("section") ? cmd.getProperty ("section", {}).toString() : juce::String ("mix");
            srcStart = s0;
        }

        if (audio.size() < 2 || audio[0].size() < 4410)
            return resultObj (false, { { "error", "source too short (need at least 0.1 s)" } });

        if ((model == 53 || model == songModel) && (double) audio[0].size() / separation::sampleRate > maxSeconds53 + 0.01)
            return resultObj (false, { { "error", tooLong53() } });

        if (model == drumKitModel && (double) audio[0].size() / separation::sampleRate > drumkit::maxSeconds)
            return resultObj (false, { { "error", "drumKit takes at most " + juce::String ((int) (drumkit::maxSeconds / 60.0)) + " minutes per call" } });

        if (dir == juce::File())
        {
            if (! ctx.tree.has_value() || ! ctx.tree->projectDir.isDirectory())
                return resultObj (false, { { "error", juce::String::fromUTF8 ("no project open — give dir, or a file source (stems go to the config folder)") } });

            dir = ctx.tree->projectDir.getChildFile ("media").getChildFile ("stems")
                      .getNonexistentChildFile (juce::File::createLegalFileName (baseName), {}, false);
        }

        // Stems are made from the source: note the origin (applies if
        // a folder is locked later)
        for (auto& w : wanted)
            recordOrigins (dir.getChildFile (w + ".wav"), stemInputs);

        // addClip commands for the result (only with insertSection)
        const double seconds = (double) audio[0].size() / separation::sampleRate;

        auto job = ctx.jobs->create ("separateStems");
        auto left = std::make_shared<std::vector<float>> (std::move (audio[0]));
        auto right = std::make_shared<std::vector<float>> (std::move (audio[1]));

        std::function<juce::ThreadPoolJob::JobStatus()> work ([job, left, right, dir, wanted, insertSection, insertStart, reuse, model]
        {
            separation::Stems out;
            juce::String err;
            std::vector<bool> keep (stemCount (model));

            for (size_t s = 0; s < keep.size(); ++s)
                keep[s] = wanted.contains (stemName (model, s));

            auto onProgress = [job] (double p) { job->progress = 0.95 * p; return ! job->cancel.load(); };
            auto ok = reuse || (model == drumKitModel ? drumkit::separate (*left, *right, out, onProgress, err)
                                : model == songModel    ? separation::separateSong (*left, *right, out, onProgress, err)
                                                      : separation::separate (*left, *right, model, out, onProgress, err, keep));
            auto result = new juce::DynamicObject();
            juce::Array<juce::var> stems, commands, silent;

            // The parsed var must stay alive while known is used (as a
            // temporary in the if condition, known pointed to freed memory)
            const auto knownSilent = reuse && skipsSilent (model) ? juce::JSON::parse (dir.getChildFile ("silent.json")) : juce::var();

            if (auto* known = knownSilent.getArray())
                for (auto& w : wanted)
                    if (known->contains (w))
                        silent.add (w);

            if (ok)
            {
                dir.createDirectory();

                for (size_t s = 0; s < stemCount (model); ++s)
                {
                    auto name = stemName (model, s);

                    if (! wanted.contains (name) || silent.contains (name))
                        continue;

                    // 53 classes, drum kit: one that does not sound gets no file
                    if (! reuse && skipsSilent (model) && stemDb (out[s]) < silentDb53)
                    {
                        silent.add (name);
                        continue;
                    }

                    auto f = dir.getChildFile (name + ".wav");

                    if (! reuse && ! writeWav (f, out[s], separation::sampleRate))
                    {
                        err = "cannot write " + f.getFullPathName();
                        break;
                    }

                    auto so = new juce::DynamicObject();
                    so->setProperty ("stem", name);
                    so->setProperty ("file", f.getFullPathName());
                    stems.add (juce::var (so));

                    if (insertSection.isNotEmpty())
                    {
                        auto co = new juce::DynamicObject();
                        co->setProperty ("op", "addClip");
                        co->setProperty ("track", -1);
                        co->setProperty ("file", f.getFullPathName());
                        co->setProperty ("section", insertSection);
                        co->setProperty ("start", insertStart);
                        commands.add (juce::var (co));
                    }
                }
            }

            if (ok && ! reuse && skipsSilent (model))
                dir.getChildFile ("silent.json").replaceWithText (juce::JSON::toString (juce::var (silent), true));

            result->setProperty ("dir", dir.getFullPathName());
            result->setProperty ("model", model == drumKitModel ? "idm" : model == 53 || model == songModel ? "mega53" : "scnet");
            result->setProperty ("stems", stems);

            if (skipsSilent (model))
                result->setProperty ("silent", silent);   // stems without sound (no file)

            if (reuse)
                result->setProperty ("cached", true);   // already separated, nothing recomputed

            if (insertSection.isNotEmpty())
                result->setProperty ("addClipCommands", commands);

            {
                const std::lock_guard<std::mutex> sl (job->lock);
                job->error = err;
                job->result = juce::var (result);
            }

            job->progress = 1.0;
            job->done = true;
            return juce::ThreadPoolJob::jobHasFinished;
        });

        // Cache hit: nothing to compute, done right away. In the pool (one
        // thread) it would otherwise wait behind a running separation (
        // 2026-11-09)
        if (reuse)
            work();
        else
            ctx.jobs->pool.addJob (std::move (work));

        auto res = jobVar (*job);
        res.getDynamicObject()->setProperty ("seconds", std::round (seconds * 10.0) / 10.0);
        res.getDynamicObject()->setProperty ("sourceStart", srcStart);
        return res;
    }

    namespace
    {
        using Stereo = std::array<std::vector<float>, 2>;

        // Level, centroid and width of a class; level relative to the mix
        struct ClassStats { double db = -120.0, centroidHz = 0.0, correlation = 0.0; };

        ClassStats statsOf (const Stereo& x, double mixPower)
        {
            ClassStats st;
            const size_t n = juce::jmin (x[0].size(), x[1].size());

            if (n == 0)
                return st;

            double ll = 0.0, rr = 0.0, lr = 0.0;

            for (size_t i = 0; i < n; ++i)
                ll += (double) x[0][i] * x[0][i], rr += (double) x[1][i] * x[1][i], lr += (double) x[0][i] * x[1][i];

            const double p = (ll + rr) / (2.0 * (double) n);
            st.db = p > 0.0 && mixPower > 0.0 ? 10.0 * std::log10 (p / mixPower) : -120.0;
            st.correlation = ll > 1.0e-12 && rr > 1.0e-12 ? lr / std::sqrt (ll * rr) : 0.0;

            // Centroid of the power (mid L+R, Hann, 4096 blocks)
            constexpr int order = 12, size = 1 << order;
            juce::dsp::FFT fft (order);
            juce::dsp::WindowingFunction<float> win ((size_t) size, juce::dsp::WindowingFunction<float>::hann);
            std::vector<float> buf (2 * size);
            double num = 0.0, den = 0.0;

            for (size_t pos = 0; pos + size <= n; pos += size)
            {
                for (int i = 0; i < size; ++i)
                    buf[(size_t) i] = 0.5f * (x[0][pos + (size_t) i] + x[1][pos + (size_t) i]);

                std::fill (buf.begin() + size, buf.end(), 0.0f);
                win.multiplyWithWindowingTable (buf.data(), (size_t) size);
                fft.performFrequencyOnlyForwardTransform (buf.data());

                for (int b = 1; b <= size / 2; ++b)
                {
                    const double pw = (double) buf[(size_t) b] * buf[(size_t) b];
                    num += pw * b * separation::sampleRate / size;
                    den += pw;
                }
            }

            st.centroidHz = den > 0.0 ? num / den : 0.0;
            return st;
        }

        double meanPower (const Stereo& x)
        {
            double p = 0.0;

            for (auto& c : x)
                for (auto v : c)
                    p += (double) v * v;

            return p / (double) juce::jmax ((size_t) 1, x[0].size() + x[1].size());
        }

        double dot (const Stereo& a, const Stereo& b)
        {
            double s = 0.0;

            for (size_t c = 0; c < 2; ++c)
                for (size_t i = 0, n = juce::jmin (a[c].size(), b[c].size()); i < n; ++i)
                    s += (double) a[c][i] * b[c][i];

            return s;
        }

        // Power spectrogram (L and R added, Hann 2048, hop 1024)
        // as frames x bins — phase independent: two renders with
        // free-running oscillators (Surge, 4OSC) have the same energy
        // per cell, but no dot product
        std::vector<float> powerSpec (const Stereo& x)
        {
            constexpr int order = 11, size = 1 << order, hop = size / 2, bins = size / 2 + 1;
            const size_t n = juce::jmin (x[0].size(), x[1].size());
            std::vector<float> out;

            if (n < (size_t) size)
                return out;

            juce::dsp::FFT fft (order);
            juce::dsp::WindowingFunction<float> win ((size_t) size, juce::dsp::WindowingFunction<float>::hann, false);
            std::vector<float> buf (2 * size);

            for (size_t pos = 0; pos + size <= n; pos += hop)
            {
                const size_t row = out.size();
                out.resize (row + bins, 0.0f);

                for (size_t c = 0; c < 2; ++c)
                {
                    std::copy (x[c].begin() + (std::ptrdiff_t) pos, x[c].begin() + (std::ptrdiff_t) (pos + size), buf.begin());
                    std::fill (buf.begin() + size, buf.end(), 0.0f);
                    win.multiplyWithWindowingTable (buf.data(), (size_t) size);
                    fft.performFrequencyOnlyForwardTransform (buf.data());

                    for (int b = 0; b < bins; ++b)
                        out[row + (size_t) b] += buf[(size_t) b] * buf[(size_t) b];
                }
            }

            return out;
        }

        // Classes contained in another one (drums, vocal) —
        // without their own hints, otherwise every missing snare was reported twice
        bool childClass (const juce::String& c)
        {
            return c == "kick" || c == "snare" || c == "hh" || c == "toms" || c == "lead-vocal" || c == "back-vocal";
        }

        juce::String dbText (double v) { return v <= silentDb53 ? juce::String ("none") : juce::String (v, 1) + " dB"; }

        Stereo readStereo (const juce::File& f)
        {
            Stereo out;
            std::unique_ptr<juce::AudioFormatReader> r (juce::WavAudioFormat().createReaderFor (new juce::FileInputStream (f), true));

            if (r == nullptr)
                return out;

            juce::AudioBuffer<float> buf ((int) juce::jmax (2u, r->numChannels), (int) r->lengthInSamples);
            r->read (&buf, 0, (int) r->lengthInSamples, 0, true, true);

            for (int c = 0; c < 2; ++c)
                out[(size_t) c].assign (buf.getReadPointer (c), buf.getReadPointer (c) + buf.getNumSamples());

            return out;
        }
    }

    // compareClasses: instrument classes (mega53) of the own mix and of the
    // reference as a background job — per class the level relative to the respective
    // mix, centroid and width; per own track, in which classes it
    // lands (its render projected onto the classes of the own mix, without
    // another model run). Field test 1m: pad, offbeat synth and guitar
    // all landed in synth, the original had guitar/strings — no
    // per-track comparison against its stem showed that. The separation of the
    // reference is cached as with separateStems {stems: 53}.
    juce::var opCompareClasses (DawdContext& ctx, const juce::var& cmd)
    {
        // ignore: classes the rebuild deliberately leaves out (vocal, if the
        // job builds without vocals) — in the table, without a hint
        juce::StringArray ignore;

        if (auto* list = cmd.getProperty ("ignore", {}).getArray())
            for (auto& v : *list)
            {
                if (! isClassName (v.toString()))
                    return resultObj (false, { { "error", "unknown class " + v.toString() + juce::String::fromUTF8 (" in ignore — the 53-class model knows ")
                                                          + juce::StringArray (separation::classNames53.data(), (int) separation::classNames53.size()).joinIntoString (", ") } });

                ignore.add (v.toString());
            }
        else if (! cmd.getProperty ("ignore", {}).isVoid())
            return resultObj (false, { { "error", "ignore must be a list of class names" } });

        auto refFile = juce::File (cmd.getProperty ("file", {}).toString());

        if (cmd.getProperty ("file", {}).toString().isEmpty() || ! refFile.existsAsFile())
            return resultObj (false, { { "error", "no such file: " + cmd.getProperty ("file", {}).toString() } });

        if (auto err = blockedFileError (ctx, refFile); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (auto err = separation::available (53); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        // Own side: the mix range (section, start/end) as in analyze
        auto mixCmd = cmd.clone();
        mixCmd.getDynamicObject()->removeProperty ("track");
        auto tmp = uniqueTempFile ("dawd-classes", ".wav");
        const juce::ScopeGuard removeTmp { [&] { tmp.deleteFile(); } };
        double s0 = 0.0, s1 = 0.0;
        int unused = -1;

        if (auto err = renderMixRange (ctx, mixCmd, tmp, s0, s1, unused); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (auto err = checkMixLicence (ctx, s0, s1, -1, true); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        auto loadFile = [&ctx] (const juce::File& f, double from, double to, Stereo& out) -> juce::String
        {
            std::unique_ptr<juce::AudioFormatReader> reader (ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (f));

            if (reader == nullptr)
                return "cannot read audio file: " + f.getFileName();

            const auto length = (double) reader->lengthInSamples / reader->sampleRate;

            if (to < 0.0)
                to = length;

            if (from < 0.0 || to <= from || from >= length)
                return "need 0 <= referenceStart < referenceEnd within the file (" + juce::String (length, 3) + " s)";

            to = juce::jmin (to, length);
            auto a = transcription::loadResampled (*reader, (juce::int64) (from * reader->sampleRate),
                                                   (juce::int64) ((to - from) * reader->sampleRate), separation::sampleRate, 2);

            if (a.size() < 2)
                return "cannot read audio file: " + f.getFileName();

            out = { std::move (a[0]), std::move (a[1]) };
            return {};
        };

        auto mine = std::make_shared<Stereo>();

        if (auto err = loadFile (tmp, 0.0, -1.0, *mine); err.isNotEmpty())
            return resultObj (false, { { "error", "cannot read render" } });

        const double seconds = (double) (*mine)[0].size() / separation::sampleRate;

        if (seconds > maxSeconds53 + 0.01)
            return resultObj (false, { { "error", "the 53-class model takes at most " + juce::String ((int) maxSeconds53)
                                                    + juce::String::fromUTF8 (" s per side (it runs ~3.6 s per second of audio) — give a section or start/end") } });

        if (meanPower (*mine) <= 1.0e-12)
            return resultObj (false, { { "error", "the project is silent in " + juce::String (s0, 2) + "-" + juce::String (s1, 2) + " s - nothing to compare" } });

        // Reference: from referenceStart as long as the own side (or up to referenceEnd)
        const double refStart = (double) cmd.getProperty ("referenceStart", 0.0);
        const double refEnd = cmd.hasProperty ("referenceEnd") ? (double) cmd.getProperty ("referenceEnd", 0.0) : refStart + seconds;
        auto ref = std::make_shared<Stereo>();

        if (refEnd - refStart > maxSeconds53 + 0.01)
            return resultObj (false, { { "error", "the 53-class model takes at most " + juce::String ((int) maxSeconds53) + juce::String::fromUTF8 (" s per side — shorten referenceStart/referenceEnd") } });

        if (auto err = loadFile (refFile, refStart, refEnd, *ref); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        auto refRange = juce::var (new juce::DynamicObject());
        refRange.getDynamicObject()->setProperty ("start", refStart);
        refRange.getDynamicObject()->setProperty ("end", refStart + (double) (*ref)[0].size() / separation::sampleRate);
        const auto refDir = stemCacheDir (ctx, refFile, refRange, 53);

        // Own tracks one by one (without master chain), for the assignment
        struct TrackAudio { int index; juce::String name; Stereo audio; };
        auto tracks = std::make_shared<std::vector<TrackAudio>>();

        if ((bool) cmd.getProperty ("tracks", true))
        {
            auto users = userTracks (*ctx.edit);

            for (int i = 0; i < users.size(); ++i)
            {
                if (laneGroupOf (*users[i]) != nullptr)
                    continue;   // lane: belongs to the track before it

                auto tc = mixCmd.clone();
                tc.getDynamicObject()->setProperty ("track", i);
                auto tt = uniqueTempFile ("dawd-classes-track", ".wav");
                const juce::ScopeGuard removeTt { [&] { tt.deleteFile(); } };
                double a = 0.0, b = 0.0;
                int ti = -1;

                if (renderMixRange (ctx, tc, tt, a, b, ti).isNotEmpty())
                    continue;   // no clips in the range

                TrackAudio ta { i, users[i]->getName(), {} };

                if (loadFile (tt, 0.0, -1.0, ta.audio).isEmpty() && meanPower (ta.audio) > 1.0e-10)
                    tracks->push_back (std::move (ta));
            }
        }

        auto job = ctx.jobs->create ("compareClasses");

        ctx.jobs->pool.addJob (std::function<juce::ThreadPoolJob::JobStatus()> ([job, mine, ref, refDir, tracks, s0, s1, refStart, ignore]
        {
            juce::String err;
            separation::Stems refOut, mineOut;
            constexpr size_t count = separation::classNames53.size();

            // Reference from the cache if all classes are there (file or silent.json)
            bool cached = refDir.isDirectory();
            auto silentList = juce::JSON::parse (refDir.getChildFile ("silent.json"));

            for (auto* c : separation::classNames53)
                cached = cached && (refDir.getChildFile (juce::String (c) + ".wav").existsAsFile()
                                    || (silentList.getArray() != nullptr && silentList.getArray()->contains (juce::String (c))));

            if (cached)
            {
                refOut.assign (count, {});

                for (size_t k = 0; k < count; ++k)
                    if (auto f = refDir.getChildFile (juce::String (separation::classNames53[k]) + ".wav"); f.existsAsFile())
                        refOut[k] = readStereo (f);
            }

            bool ok = cached || separation::separate ((*ref)[0], (*ref)[1], 53, refOut,
                                                      [job] (double p) { job->progress = 0.48 * p; return ! job->cancel.load(); }, err);

            if (ok && ! cached)
            {
                // For the next comparison against the same reference
                refDir.createDirectory();
                juce::Array<juce::var> silent;

                for (size_t k = 0; k < count; ++k)
                    if (stemDb (refOut[k]) < silentDb53)
                        silent.add (juce::String (separation::classNames53[k]));
                    else
                        writeWav (refDir.getChildFile (juce::String (separation::classNames53[k]) + ".wav"), refOut[k], separation::sampleRate);

                refDir.getChildFile ("silent.json").replaceWithText (juce::JSON::toString (juce::var (silent), true));
            }

            ok = ok && separation::separate ((*mine)[0], (*mine)[1], 53, mineOut,
                                             [job] (double p) { job->progress = 0.5 + 0.48 * p; return ! job->cancel.load(); }, err);

            auto result = new juce::DynamicObject();

            if (ok)
            {
                const double refP = meanPower (*ref), mineP = meanPower (*mine);
                std::vector<ClassStats> rs (count), ys (count);
                juce::Array<juce::var> classes, trackList;
                juce::StringArray hints;

                for (size_t k = 0; k < count; ++k)
                {
                    rs[k] = statsOf (refOut[k], refP);
                    ys[k] = statsOf (mineOut[k], mineP);
                }

                // Assignment: per time-frequency cell the share of class k
                // in the mix energy, weighted with the energy of the track there
                // — independent of fader, master chain and phase (a
                // dot product track/class hit 96 % at times, nothing at others, with free-running
                // oscillators); the classes
                // overlap, the shares do not sum to 1
                std::vector<std::vector<std::pair<size_t, double>>> shares (tracks->size());
                const auto mixSpec = powerSpec (*mine);
                std::vector<std::vector<float>> classSpec (count);

                if (! tracks->empty())
                    for (size_t k = 0; k < count; ++k)
                        if (ys[k].db > -40.0)
                            classSpec[k] = powerSpec (mineOut[k]);

                for (size_t t = 0; t < tracks->size(); ++t)
                {
                    const auto& ta = (*tracks)[t];
                    const auto spec = powerSpec (ta.audio);
                    const size_t cells = juce::jmin (spec.size(), mixSpec.size());
                    const double total = std::accumulate (spec.begin(), spec.begin() + (std::ptrdiff_t) cells, 0.0);
                    auto to = new juce::DynamicObject();
                    juce::Array<juce::var> cls;

                    if (total > 0.0)
                    {
                        for (size_t k = 0; k < count; ++k)
                        {
                            if (classSpec[k].size() < cells)
                                continue;

                            double in = 0.0;

                            for (size_t i = 0; i < cells; ++i)
                                in += (double) spec[i] * juce::jmin (1.0, (double) classSpec[k][i] / ((double) mixSpec[i] + 1.0e-9));

                            if (auto sh = in / total; sh >= 0.15)
                                shares[t].push_back ({ k, sh });
                        }

                        std::sort (shares[t].begin(), shares[t].end(), [] (auto& a, auto& b) { return a.second > b.second; });
                    }

                    for (size_t j = 0; j < shares[t].size() && j < 4; ++j)
                    {
                        auto co = new juce::DynamicObject();
                        co->setProperty ("class", separation::classNames53[shares[t][j].first]);
                        co->setProperty ("share", std::round (juce::jmin (1.0, shares[t][j].second) * 100.0) / 100.0);
                        cls.add (juce::var (co));
                    }

                    to->setProperty ("track", ta.index);
                    to->setProperty ("name", ta.name);
                    to->setProperty ("classes", cls);
                    trackList.add (juce::var (to));
                }

                // Tracks that land in class k (share >= 0.3), as text
                auto tracksIn = [&] (size_t k)
                {
                    juce::StringArray out;

                    for (size_t t = 0; t < tracks->size(); ++t)
                        for (auto& [c, sh] : shares[t])
                            if (c == k && sh >= 0.3)
                                out.add ((*tracks)[t].name + " " + juce::String (juce::roundToInt (juce::jmin (1.0, sh) * 100.0)) + " %");

                    return out.joinIntoString (", ");
                };

                // The strongest classes of the reference that are missing in the own mix
                juce::StringArray refOnly, mineOnly;
                std::vector<size_t> order (count);
                std::iota (order.begin(), order.end(), (size_t) 0);
                std::sort (order.begin(), order.end(), [&] (size_t a, size_t b) { return juce::jmax (rs[a].db, ys[a].db) > juce::jmax (rs[b].db, ys[b].db); });

                // Classes with the same signal (correlation >= 0.9 on one
                // side) form a group: one hint under the name
                // "guitar/electric-guitar/strings" instead of three identical ones
                // (field test 1m: the three carried the same thing in the chorus)
                std::vector<size_t> rep (count);
                std::iota (rep.begin(), rep.end(), (size_t) 0);
                std::function<size_t (size_t)> root = [&] (size_t k) { return rep[k] == k ? k : rep[k] = root (rep[k]); };

                for (auto [out, st] : { std::pair { &refOut, &rs }, std::pair { &mineOut, &ys } })
                    for (size_t a = 0; a < count; ++a)
                        for (size_t b = a + 1; b < count && (*st)[a].db > -40.0; ++b)
                            if ((*st)[b].db > -40.0 && ! childClass (separation::classNames53[a]) && ! childClass (separation::classNames53[b]))
                                if (dot ((*out)[a], (*out)[b]) >= 0.9 * std::sqrt (dot ((*out)[a], (*out)[a]) * dot ((*out)[b], (*out)[b])))
                                    rep[root (b)] = root (a);

                // Name of a group in the order of order (loudest first)
                auto groupName = [&] (size_t k)
                {
                    juce::StringArray members;

                    for (auto j : order)
                        if (root (j) == root (k))
                            members.add (separation::classNames53[j]);

                    return members.joinIntoString ("/");
                };

                std::vector<bool> hinted (count, false);

                for (auto k : order)
                {
                    const auto rdb = juce::jmax (rs[k].db, silentDb53), ydb = juce::jmax (ys[k].db, silentDb53);

                    if (juce::jmax (rdb, ydb) < -40.0)
                        continue;

                    const auto group = groupName (k);
                    auto co = new juce::DynamicObject();
                    co->setProperty ("class", juce::String (separation::classNames53[k]));

                    if (group.contains ("/"))
                        co->setProperty ("group", group);
                    co->setProperty ("referenceDb", rdb <= silentDb53 ? juce::var() : juce::var (std::round (rdb * 10.0) / 10.0));
                    co->setProperty ("yoursDb", ydb <= silentDb53 ? juce::var() : juce::var (std::round (ydb * 10.0) / 10.0));
                    co->setProperty ("deltaDb", std::round ((ydb - rdb) * 10.0) / 10.0);

                    if (rdb > -40.0)
                    {
                        co->setProperty ("referenceCentroidHz", juce::roundToInt (rs[k].centroidHz));
                        co->setProperty ("referenceCorrelation", std::round (rs[k].correlation * 100.0) / 100.0);
                    }

                    if (ydb > -40.0)
                    {
                        co->setProperty ("yoursCentroidHz", juce::roundToInt (ys[k].centroidHz));
                        co->setProperty ("yoursCorrelation", std::round (ys[k].correlation * 100.0) / 100.0);
                    }

                    if (auto in = tracksIn (k); in.isNotEmpty())
                        co->setProperty ("yourTracks", in);

                    classes.add (juce::var (co));

                    // One hint per group (from the loudest class); none
                    // for sub-classes and deliberately omitted classes
                    if (childClass (separation::classNames53[k]) || ignore.contains (separation::classNames53[k]) || hinted[root (k)])
                        continue;

                    hinted[root (k)] = true;
                    const auto& name = group;

                    if (rdb >= -30.0 && ydb < rdb - 15.0)
                    {
                        hints.add (name + " is in the reference (" + dbText (rdb) + ") but nearly not in your mix (" + dbText (ydb) + ")");
                        refOnly.add (name + " " + dbText (rdb));
                    }
                    else if (ydb >= -30.0 && rdb < ydb - 15.0)
                    {
                        auto in = tracksIn (k);
                        hints.add (name + " is in your mix (" + dbText (ydb) + (in.isNotEmpty() ? ": " + in : juce::String())
                                   + ") but nearly not in the reference (" + dbText (rdb) + ")");
                        mineOnly.add (name + (in.isNotEmpty() ? " (" + in + ")" : juce::String()));
                    }
                    else if (rdb >= -30.0 && ydb >= -30.0 && std::abs (ydb - rdb) >= 6.0)
                    {
                        auto in = tracksIn (k);
                        hints.add (name + " is " + juce::String (std::abs (ydb - rdb), 1) + " dB " + (ydb > rdb ? "louder" : "quieter")
                                   + " in your mix (" + dbText (ydb) + (in.isNotEmpty() ? ": " + in : juce::String()) + " vs " + dbText (rdb) + ")");

                        // Field test 1m: pad, offbeat synth and bass all in
                        // synth, 12.6 dB above the reference — that belongs in
                        // the summary, not only classes that are missing
                        if (ydb > rdb)
                            mineOnly.add (name + " +" + juce::String (ydb - rdb, 1) + " dB" + (in.isNotEmpty() ? " (" + in + ")" : juce::String()));
                    }
                    else if (rdb >= -30.0 && ydb >= -30.0 && rs[k].centroidHz > 0.0 && ys[k].centroidHz > 0.0
                             && std::abs (std::log2 (ys[k].centroidHz / rs[k].centroidHz)) >= 0.6)
                        hints.add (name + " is " + (ys[k].centroidHz > rs[k].centroidHz ? "brighter" : "darker") + " in your mix (centroid "
                                   + juce::String (juce::roundToInt (ys[k].centroidHz)) + " vs " + juce::String (juce::roundToInt (rs[k].centroidHz)) + " Hz)");
                }

                // Summary: own tracks in a class that the
                // reference lacks, and what the reference has instead
                if (! mineOnly.isEmpty() && ! refOnly.isEmpty())
                    hints.insert (0, "your " + mineOnly.joinIntoString (", ") + " part(s) may be the wrong instrument: the reference has "
                                         + refOnly.joinIntoString (", ") + " instead");

                juce::Array<juce::var> hintList;

                for (auto& h : hints)
                    hintList.add (h);

                result->setProperty ("model", "mega53");
                result->setProperty ("start", s0);
                result->setProperty ("end", s1);
                result->setProperty ("referenceStart", refStart);
                result->setProperty ("referenceCached", cached);
                result->setProperty ("referenceDir", refDir.getFullPathName());
                result->setProperty ("classes", classes);
                result->setProperty ("tracks", trackList);
                result->setProperty ("hints", hintList);
            }

            {
                const std::lock_guard<std::mutex> sl (job->lock);
                job->error = err;
                job->result = juce::var (result);
            }

            job->progress = 1.0;
            job->done = true;
            return juce::ThreadPoolJob::jobHasFinished;
        }));

        auto res = jobVar (*job);
        res.getDynamicObject()->setProperty ("seconds", std::round (seconds * 10.0) / 10.0);
        return res;
    }

    juce::File wholeFileStemsDir (DawdContext& ctx, const juce::File& file) { return stemCacheDir (ctx, file, {}, 4); }

    namespace
    {
        // Source range of fileStemsNow; "" or the reason why it cannot be separated
        juce::String openFileRange (DawdContext& ctx, const juce::var& cmd, std::unique_ptr<juce::AudioFormatReader>& reader,
                                    double& start, double& end)
        {
            if (auto err = separation::available (53); err.isNotEmpty())
                return err;

            auto file = juce::File (cmd.getProperty ("file", {}).toString());

            if (! file.existsAsFile())
                return "no such file: " + cmd.getProperty ("file", {}).toString();

            if (auto e = blockedFileError (ctx, file); e.isNotEmpty())
                return e;

            reader.reset (ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (file));

            if (reader == nullptr)
                return "cannot read audio file: " + file.getFileName();

            const auto length = (double) reader->lengthInSamples / reader->sampleRate;
            start = (double) cmd.getProperty ("start", 0.0);
            end = cmd.hasProperty ("end") ? (double) cmd.getProperty ("end", 0.0) : length;

            if (start < 0.0 || end <= start || end > length + 1e-3)
                return "need 0 <= start < end <= file length (" + juce::String (length, 3) + " s)";

            if (end - start > maxSeconds53 + 0.01)
                return tooLong53();

            return end - start < 0.1 ? juce::String ("source too short (need at least 0.1 s)") : juce::String();
        }
    }

    juce::String fileStemsError (DawdContext& ctx, const juce::var& cmd)
    {
        std::unique_ptr<juce::AudioFormatReader> reader;
        double start = 0.0, end = 0.0;
        return openFileRange (ctx, cmd, reader, start, end);
    }

    juce::String fileStemsNow (DawdContext& ctx, const juce::var& cmd, juce::File& dir, bool& cached,
                               const std::function<bool (double)>& progress)
    {
        std::unique_ptr<juce::AudioFormatReader> reader;
        double start = 0.0, end = 0.0;

        if (auto err = openFileRange (ctx, cmd, reader, start, end); err.isNotEmpty())
            return err;

        const auto file = juce::File (cmd.getProperty ("file", {}).toString());
        dir = stemCacheDir (ctx, file, cmd, songModel);
        const auto silentFile = dir.getChildFile ("silent.json");
        const auto knownSilent = juce::JSON::parse (silentFile);
        cached = true;

        for (juce::String n : separation::stemNamesSong)
            cached = cached && (dir.getChildFile (n + ".wav").existsAsFile()
                                || (knownSilent.getArray() != nullptr && knownSilent.getArray()->contains (n)));

        if (cached)
            return {};

        auto audio = transcription::loadResampled (*reader, (juce::int64) (start * reader->sampleRate),
                                                   (juce::int64) ((end - start) * reader->sampleRate), separation::sampleRate, 2);

        if (audio.size() < 2 || audio[0].empty())
            return "cannot read audio file: " + file.getFileName();

        separation::Stems out;
        juce::String err;

        if (! separation::separateSong (audio[0], audio[1], out, progress, err))
            return err;

        dir.createDirectory();
        juce::Array<juce::var> silent;

        for (size_t s = 0; s < out.size(); ++s)
        {
            const auto f = dir.getChildFile (stemName (songModel, s) + ".wav");
            recordOrigins (f, { file.getFullPathName() });

            // Like separateStems: a stem that does not sound gets no file
            if (stemDb (out[s]) < silentDb53)
            {
                f.deleteFile();
                silent.add (stemName (songModel, s));
            }
            else if (! writeWav (f, out[s], separation::sampleRate))
                return "cannot write " + f.getFullPathName();
        }

        silentFile.replaceWithText (juce::JSON::toString (juce::var (silent), true));
        return {};
    }

    // State of a job; wait (seconds, up to 60) waits for the end, cancel
    // aborts. Without job: all jobs.
    juce::var opJobStatus (DawdContext& ctx, const juce::var& cmd)
    {
        auto id = cmd.getProperty ("job", {}).toString();

        // Without job: the list without results (field test remix-1: all
        // results were very long) — the result with jobStatus {job}
        if (id.isEmpty())
        {
            juce::Array<juce::var> all;

            for (auto& [jid, j] : ctx.jobs->jobs)
            {
                auto full = jobVar (*j);
                auto o = new juce::DynamicObject();

                for (auto key : { "job", "kind", "status", "progress", "seconds", "error" })
                    if (full.hasProperty (key))
                        o->setProperty (key, full.getProperty (key, {}));

                all.add (juce::var (o));
            }

            return resultObj (true, { { "jobs", all }, { "note", "results only with jobStatus {job}" } });
        }

        auto it = ctx.jobs->jobs.find (id);

        if (it == ctx.jobs->jobs.end())
            return resultObj (false, { { "error", "no such job: " + id } });

        auto& j = *it->second;

        if ((bool) cmd.getProperty ("cancel", false))
            j.cancel = true;

        // A job on the message thread would not get further here: wait applies
        // to it only over HTTP (main.cpp waits on the thread of the
        // connection), in batch jobStatus answers immediately
        auto waitMs = j.onMessageThread ? 0 : (int) (juce::jlimit (0.0, 60.0, (double) cmd.getProperty ("wait", 0.0)) * 1000.0);

        for (auto end = juce::Time::getMillisecondCounter() + (juce::uint32) waitMs;
             ! j.done && juce::Time::getMillisecondCounter() < end;)
            juce::Thread::sleep (50);

        return jobVar (j);
    }
}
