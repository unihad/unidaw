#include "AnalysisSource.h"
#include "../Transcription.h"
#include "../EngineHelpers.h"
#include "../Origins.h"
#include "../Progress.h"
#include "../SampleLibrary.h"

#include <tuple>

namespace dawd
{
    namespace
    {
        double round3 (double v) { return std::round (v * 1000.0) / 1000.0; }

        void fill (AnalysisSource& src, juce::AudioFormatReader& reader, juce::int64 s0, juce::int64 n)
        {
            // Each of them reads the range once, the peak at the end too
            const int passes = 1 + (src.want22k ? 1 : 0) + (src.wantMono ? 1 : 0) + (src.wantStereo ? 1 : 0);
            int pass = 0;
            auto next = [&] (auto&& read)
            {
                const double from = (double) pass++ / passes;
                return progress::part (from, (double) pass / passes, read);
            };

            if (src.want22k)
                src.audio22k = next ([&] { return transcription::loadMono22k (reader, s0, n); });

            if (src.wantMono)
                src.audio = next ([&] { return analysis::loadMono (reader, s0, n); });

            if (src.wantStereo)
                src.stereo = next ([&] { return transcription::loadResampled (reader, s0, n, AnalysisSource::stereoRate, 2); });

            // Peak and clipping: four equal samples in a row from 0.99 are
            // a flat peak (2026-10-25: a 24-bit render of the own
            // track clipped at 0 dBFS, compareVoice reported register,
            // voices and rhythm from the distortion)
            const int chans = (int) juce::jmin (2u, reader.numChannels);
            juce::AudioBuffer<float> buf (chans, 65536);
            std::vector<int> same ((size_t) chans, 0);
            std::vector<float> last ((size_t) chans, 0.0f);
            src.peak = 0.0f;
            src.clipRuns = 0;

            for (juce::int64 pos = 0; pos < n; pos += buf.getNumSamples())
            {
                progress::at ((pass + (double) pos / (double) n) / passes);
                const int len = (int) juce::jmin ((juce::int64) buf.getNumSamples(), n - pos);
                reader.read (&buf, 0, len, s0 + pos, true, chans > 1);

                for (int c = 0; c < chans; ++c)
                {
                    auto* x = buf.getReadPointer (c);

                    for (int i = 0; i < len; ++i)
                    {
                        const float a = std::abs (x[i]);
                        src.peak = juce::jmax (src.peak, a);

                        if (a >= 0.99f && x[i] == last[(size_t) c])
                        {
                            if (++same[(size_t) c] == 3)
                                ++src.clipRuns;
                        }
                        else
                            same[(size_t) c] = 0;

                        last[(size_t) c] = x[i];
                    }
                }
            }
        }

        // External instruments that a track (track >= 0) or the whole mix
        // plays: name per module
        juce::StringArray externalInstruments (te::Edit& edit, int track)
        {
            juce::StringArray names;
            auto users = userTracks (edit);

            for (int i = 0; i < users.size(); ++i)
            {
                if ((track >= 0 && i != track) || ! isMidiTrack (*users[i]) || laneGroupOf (*users[i]) != nullptr)
                    continue;

                for (auto& id : instrumentsOf (edit, *users[i]))
                    if (auto* mt = findModuleTrack (edit, id))
                        if (auto* ep = dynamic_cast<te::ExternalPlugin*> (modulePlugin (*mt)))
                            names.addIfNotAlreadyThere (ep->getName());
            }

            return names;
        }

        // Integrated loudness (EBU R128) of two channels at rate
        double lufsOf (const std::vector<std::vector<float>>& x, double rate)
        {
            te::LoudnessMeter meter;
            const int block = 4096;
            meter.prepare (rate, 2, block);
            const size_t n = x.empty() ? 0 : x[0].size();

            for (size_t pos = 0; pos < n; pos += (size_t) block)
            {
                const float* ch[2] = { x[0].data() + pos, x[x.size() > 1 ? 1 : 0].data() + pos };
                meter.process (ch, 2, (int) juce::jmin ((size_t) block, n - pos));
            }

            meter.flush();
            return meter.getReadings().integratedLufs;
        }

        // Second render of the same range if an external instrument
        // plays along; distance to the first (first). Surge XT draws start phases,
        // drift and noise from a random source with a clock seed and keeps
        // effect state between renders (2026-10-26)
        juce::var renderSpread (DawdContext& ctx, const juce::var& cmd, const juce::File& first, int track)
        {
            auto plugins = externalInstruments (*ctx.edit, track);

            if (plugins.isEmpty())
                return {};

            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            auto tmp = uniqueTempFile ("dawd-spread", ".wav");
            const juce::ScopeGuard removeTmp { [&] { tmp.deleteFile(); } };
            double s = 0.0, e = 0.0;
            int t = -1;

            if (renderMixRange (ctx, cmd, tmp, s, e, t).isNotEmpty())
                return {};

            auto load = [&] (const juce::File& f)
            {
                std::unique_ptr<juce::AudioFormatReader> r (
                    ctx.engine->getAudioFileFormatManager().getWavFormat()->createReaderFor (new juce::FileInputStream (f), true));
                return r != nullptr ? transcription::loadResampled (*r, 0, r->lengthInSamples, AnalysisSource::stereoRate, 2)
                                    : std::vector<std::vector<float>> {};
            };

            auto a = load (first), b = load (tmp);

            if (a.size() < 2 || b.size() < 2)
                return {};

            // Correlation of the samples over both channels (1 = equal)
            double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0, n = 0;

            for (size_t c = 0; c < 2; ++c)
                for (size_t i = 0; i < juce::jmin (a[c].size(), b[c].size()); ++i)
                {
                    const double x = a[c][i], y = b[c][i];
                    sa += x; sb += y; saa += x * x; sbb += y * y; sab += x * y; n += 1;
                }

            const double va = saa - sa * sa / juce::jmax (1.0, n), vb = sbb - sb * sb / juce::jmax (1.0, n);
            const double corr = va > 0 && vb > 0 ? (sab - sa * sb / n) / std::sqrt (va * vb) : 1.0;
            const double la = lufsOf (a, AnalysisSource::stereoRate), lb = lufsOf (b, AnalysisSource::stereoRate);
            const double dl = la > -69.0 && lb > -69.0 ? std::abs (la - lb) : 0.0;

            juce::Array<juce::var> names;

            for (auto& p : plugins)
                names.add (p);

            auto o = new juce::DynamicObject();
            o->setProperty ("plugins", names);
            o->setProperty ("deltaLufs", std::round (dl * 100.0) / 100.0);
            o->setProperty ("correlation", std::round (corr * 1000.0) / 1000.0);
            o->setProperty ("extraSec", std::round ((juce::Time::getMillisecondCounterHiRes() - t0) / 100.0) / 10.0);
            return juce::var (o);
        }

        // Beats and bars of the song over the range of the source
        analysis::TempoResult projectGrid (te::Edit& edit, const juce::var& cmd, const AnalysisSource& src)
        {
            analysis::TempoResult g;
            auto& ts = edit.tempoSequence;

            // With section, beats and bars count from its start (field test
            // 1e: a section with a quarter before it shifted every downbeat
            // by a quarter — the bars of the edit count from song start;
            // field test 1m: a pickup of 0.11 s also put every beat
            // a 16th off, because the beats counted from 0 s)
            auto* section = cmd.hasProperty ("section") ? findSection (edit, cmd.getProperty ("section", {}).toString()) : nullptr;
            auto beatOf = [&ts] (double s) { return ts.toBeats (te::TimePosition::fromSeconds (s)).inBeats(); };
            const int bpbAtStart = ts.getTimeSigAt (te::TimePosition::fromSeconds (src.start)).numerator.get();

            // Without section the beats follow the sections too: material
            // lies in beats from the start of its section, so each section
            // counts from its own start; a first section shorter than a bar
            // is a pickup and counts back from the next one (exports of
            // field tests 1j-1n: a pickup of 0.11 s put the project grid
            // ~0.27 beats beside the detected one)
            struct Span { double from, to, phase; int bpb; };
            std::vector<Span> spans;

            if (section != nullptr)
                spans.push_back ({ -HUGE_VAL, HUGE_VAL, ts.toBeats (section->getPosition().getStart()).inBeats(), juce::jmax (1, bpbAtStart) });
            else
            {
                auto secs = sortedSections (edit);

                for (size_t i = 0; i < secs.size(); ++i)
                {
                    const auto start = secs[i]->getPosition().getStart();
                    const double next = i + 1 < secs.size() ? secs[i + 1]->getPosition().getStart().inSeconds() : HUGE_VAL;
                    const int bpb = juce::jmax (1, ts.getTimeSigAt (start).numerator.get());
                    double phase = ts.toBeats (start).inBeats();

                    if (i == 0 && next < HUGE_VAL && beatOf (next) - phase < bpb - 1.0e-6)
                        phase = beatOf (next);

                    spans.push_back ({ i == 0 ? -HUGE_VAL : start.inSeconds(), next, phase, bpb });
                }
            }

            for (auto& sp : spans)
            {
                const double lo = juce::jmax (sp.from, src.start), hi = juce::jmin (sp.to, src.end);

                for (double b = sp.phase + std::ceil (beatOf (lo) - sp.phase - 1.0e-6); lo < hi; b += 1.0)
                {
                    auto t = ts.toTime (te::BeatPosition::fromBeats (b)).inSeconds();

                    if (t >= hi - 1.0e-6)
                        break;

                    g.beats.push_back (t - src.start);

                    if (b - sp.phase - sp.bpb * std::floor ((b - sp.phase + 1.0e-6) / sp.bpb) < 0.25)
                        g.downbeats.push_back (t - src.start);
                }
            }

            // No sections: the bars of the edit
            if (spans.empty())
                for (double b = std::ceil (beatOf (src.start) - 1.0e-6);; b += 1.0)
                {
                    auto t = ts.toTime (te::BeatPosition::fromBeats (b)).inSeconds();

                    if (t >= src.end - 1.0e-6)
                        break;

                    g.beats.push_back (t - src.start);
                    auto bb = ts.toBarsAndBeats (te::TimePosition::fromSeconds (t));

                    if (bb.beats.inBeats() < 0.25 || bb.beats.inBeats() > bb.numerator - 0.25)
                        g.downbeats.push_back (t - src.start);
                }

            auto& sig = ts.getTimeSigAt (te::TimePosition::fromSeconds (src.start));
            g.bpm = ts.getBpmAt (te::TimePosition::fromSeconds (src.start));
            g.beatsPerBar = sig.numerator.get();
            return g;
        }
    }

    juce::String blockedFileError (DawdContext& ctx, const juce::File& f)
    {
        if (ctx.library == nullptr || ctx.library->blockedForAnalysis().empty())
            return {};

        for (auto& o : originsOf (f))
            if (auto by = ctx.library->analysisBlockedBy (juce::File (o)); by != juce::File())
                return "no analysis of files in " + by.getFullPathName() + " (blocked for its licence; allowAnalysis lifts it)"
                     + (o == f.getFullPathName() ? juce::String() : ": " + f.getFileName() + " is made from " + o);

        return {};
    }

    juce::String checkMixLicence (DawdContext& ctx, double start, double end, int track, bool ml)
    {
        if (ctx.library == nullptr || ctx.edit == nullptr || ctx.library->blockedForAnalysis().empty())
            return {};

        juce::StringArray found;

        for (auto& s : soundingFiles (*ctx.edit, start, end, track))
            for (auto& o : originsOf (s.file))
                if (auto by = ctx.library->analysisBlockedBy (juce::File (o)); by != juce::File())
                {
                    found.addIfNotAlreadyThere ("track \"" + s.track + "\" plays " + o
                                                + (o == s.file.getFullPathName() ? juce::String() : " (via " + s.file.getFileName() + ")"));
                    break;
                }

        if (found.isEmpty())
            return {};

        if (ml)
            return "no analysis of material from a folder blocked for its licence: " + found.joinIntoString ("; ")
                 + " - measure another track (track) or range (start/end, section), or allowAnalysis lifts it";

        ctx.licenceNotes.addIfNotAlreadyThere (found.joinIntoString ("; ")
                                               + " - from a folder blocked for its licence; measured anyway, it is your own song");
        return {};
    }

    juce::String openAnalysisSource (DawdContext& ctx, const juce::var& cmd, AnalysisSource& src)
    {
        if (cmd.hasProperty ("file"))
        {
            auto path = cmd.getProperty ("file", {}).toString();
            auto file = juce::File (path);

            if (path.isEmpty() || ! file.existsAsFile())
                return "no such file: " + path;

            if (auto e = blockedFileError (ctx, file); e.isNotEmpty())
                return e;

            src.reader.reset (ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (file));

            if (src.reader == nullptr)
                return "cannot read audio file: " + file.getFileName();

            const auto rate = src.reader->sampleRate;
            auto length = (double) src.reader->lengthInSamples / rate;
            src.start = (double) cmd.getProperty ("start", 0.0);
            src.end = cmd.hasProperty ("end") ? (double) cmd.getProperty ("end", 0.0) : length;

            if (src.start < 0.0 || src.end <= src.start || src.end > length + 1e-3)
                return "need 0 <= start < end <= file length (" + juce::String (round3 (length)) + " s)";

            src.file = file.getFullPathName();
            src.firstSample = (juce::int64) (src.start * rate);
            src.numSamples = (juce::int64) ((src.end - src.start) * rate);
            return {};
        }

        // Mix: needs an open edit (the registry does not check this,
        // because a file analysis works without a project)
        if (ctx.edit == nullptr)
            return "no edit";

        if (auto err = openMix (ctx, cmd, src); err.isNotEmpty())
            return err;

        return checkMixLicence (ctx, src.start, src.end, src.track, src.ml);
    }

    juce::String openMix (DawdContext& ctx, const juce::var& cmd, AnalysisSource& src)
    {
        src.render.file = uniqueTempFile ("dawd-detect", ".wav");
        MixRender range (ctx, *ctx.edit, src.render.file);

        if (auto err = range.open (cmd); err.isNotEmpty())
            return err;

        src.start = range.start;
        src.end = range.end;
        src.track = range.track;
        src.project.valid = true;
        src.project.grid = projectGrid (*ctx.edit, cmd, src);
        return {};
    }

    void loadOpened (AnalysisSource& src)
    {
        if (src.reader != nullptr && (src.want22k || src.wantMono || src.wantStereo))
            fill (src, *src.reader, src.firstSample, src.numSamples);
    }

    namespace
    {
        // The finished render of the mix as the source to load. Error text or ""
        juce::String openRender (DawdContext& ctx, te::Edit& edit, AnalysisSource& src)
        {
            src.reader.reset (ctx.engine->getAudioFileFormatManager().getWavFormat()->createReaderFor (new juce::FileInputStream (src.render.file), true));

            if (src.reader == nullptr)
                return "cannot read render";

            src.numSamples = src.reader->lengthInSamples;

            if (src.onRendered)
                src.onRendered (edit);

            return {};
        }

        // The opened mix, rendered in one go. Error text or ""
        juce::String renderOpened (DawdContext& ctx, const juce::var& cmd, AnalysisSource& src)
        {
            double s = 0.0, e = 0.0;
            int t = -1;

            if (auto err = renderMixRange (ctx, cmd, src.render.file, s, e, t); err.isNotEmpty())
                return err;

            return openRender (ctx, *ctx.edit, src);
        }

        // Work of a job on the analysis thread; from: progress so far
        void analyseInPool (DawdContext& ctx, std::shared_ptr<Job> job, double from, std::function<juce::var()> work)
        {
            ctx.jobs->analyses.addJob (std::function<juce::ThreadPoolJob::JobStatus()> ([job, from, work = std::move (work)]() mutable
            {
                juce::var res;
                juce::String error;

                {
                    const progress::Scope scope ([&] (double p)
                    {
                        job->progress = juce::jmax (job->progress.load(), 0.99 * (from + (1.0 - from) * p));
                        return ! job->cancel.load();
                    });

                    try
                    {
                        progress::check();
                        res = work();

                        if (! (bool) res.getProperty ("ok", false))
                            error = res.getProperty ("error", "failed").toString();
                    }
                    catch (const progress::Cancelled&)
                    {
                        error = "cancelled";
                    }
                    catch (const std::exception& e)
                    {
                        error = juce::String ("analysis failed: ") + e.what();
                    }
                }

                work = nullptr;   // the audio of the source, before the job counts as done

                {
                    const std::lock_guard<std::mutex> sl (job->lock);

                    if (error.isEmpty())
                        job->result = res;
                    else
                        job->error = error;
                }

                job->progress = 1.0;
                job->done = true;
                return juce::ThreadPoolJob::jobHasFinished;
            }));
        }

        // The own song: a copy of it renders in steps on the message thread,
        // then the analysis goes on in the pool
        struct MixAnalysis : SteppedWork
        {
            // The render takes about half of the time, of a big song more
            static constexpr double renderShare = 0.5;
            static constexpr double stepMs = 40.0;

            bool step (DawdContext&, Job& job) override
            {
                const bool more = render->step (stepMs);
                job.progress = juce::jmax (job.progress.load(), renderShare * render->progress);
                return more;
            }

            void finish (DawdContext& ctx, Job& job) override
            {
                auto error = job.cancel ? juce::String ("cancelled") : render->error;
                const auto edit = std::move (copy);

                if (error.isEmpty())
                    error = openRender (ctx, *edit, *src);

                render = nullptr;   // before its edit

                if (error.isNotEmpty())
                {
                    const std::lock_guard<std::mutex> sl (job.lock);
                    job.error = error;
                    return;
                }

                job.onMessageThread = false;
                analyseInPool (ctx, ctx.jobs->jobs[job.id], renderShare, std::move (work));
            }

            std::shared_ptr<AnalysisSource> src;
            std::function<juce::var()> work;
            std::unique_ptr<te::Edit> copy;
            std::unique_ptr<MixRender> render;   // goes before copy
        };
    }

    // file (+ start/end in seconds of the file) or the mix like in
    // analyze (section, start/end, track). Error text or "".
    juce::String loadAnalysisSource (DawdContext& ctx, const juce::var& cmd, AnalysisSource& src)
    {
        if (auto err = openAnalysisSource (ctx, cmd, src); err.isNotEmpty())
            return err;

        if (src.file.isEmpty())
            if (auto err = renderOpened (ctx, cmd, src); err.isNotEmpty())
                return err;

        loadOpened (src);

        if (src.wantSpread && src.file.isEmpty())
            src.spread = renderSpread (ctx, cmd, src.render.file, src.track);

        return {};
    }

    bool inBackground (const juce::var& cmd, double seconds)
    {
        return cmd.hasProperty ("background") ? (bool) cmd.getProperty ("background", false) : seconds > backgroundSeconds;
    }

    juce::var startAnalysisJob (DawdContext& ctx, const juce::String& kind, std::function<juce::var()> work)
    {
        auto job = ctx.jobs->create (kind);
        analyseInPool (ctx, job, 0.0, std::move (work));
        return jobVar (*job);
    }

    juce::var runAnalysis (DawdContext& ctx, const juce::String& kind, const juce::var& cmd,
                           std::shared_ptr<AnalysisSource> src, AnalysisWork compute)
    {
        const bool mix = src->file.isEmpty();

        // The hint of the reply also belongs into the result of the job
        const auto notes = ctx.licenceNotes.joinIntoString ("; ");

        auto work = [src, compute = std::move (compute), notes]
        {
            progress::part (0.0, 0.15, [&] { loadOpened (*src); });
            auto res = progress::part (0.15, 1.0, [&] { return compute (*src); });

            if (auto* o = res.getDynamicObject(); o != nullptr && notes.isNotEmpty())
                o->setProperty ("licenceNote", notes);

            return res;
        };

        if (inBackground (cmd, src->end - src->start))
        {
            if (! mix)
                return startAnalysisJob (ctx, kind, std::move (work));

            auto steps = std::make_shared<MixAnalysis>();
            steps->copy = copyEditForRender (ctx);

            // No edit file to copy: render the song itself, now
            if (steps->copy != nullptr)
            {
                steps->render = std::make_unique<MixRender> (ctx, *steps->copy, src->render.file);

                if (auto err = steps->render->open (cmd); err.isNotEmpty())
                    return resultObj (false, { { "error", err } });

                steps->src = src;
                steps->work = std::move (work);
                return startSteppedJob (ctx, kind, steps);
            }
        }

        if (mix)
            if (auto err = renderOpened (ctx, cmd, *src); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

        return work();
    }

    juce::String spreadHint (const AnalysisSource& src, const juce::String& who)
    {
        if (! src.spread.isObject())
            return {};

        const double dl = src.spread.getProperty ("deltaLufs", 0.0), corr = src.spread.getProperty ("correlation", 1.0);

        // Threshold chosen: 4OSC with seed and Surge without randomness are at
        // 1.0 / 0.0 LU (measured), Surge with randomness at correlation < 0.9
        if (corr >= 0.999 && dl < 0.05)
            return {};

        juce::StringArray names;

        if (auto* a = src.spread.getProperty ("plugins", {}).getArray())
            for (auto& n : *a)
                names.add (n.toString());

        return who + juce::String::fromUTF8 (" renders differently each time (")
               + names.joinIntoString (", ")
               + "): two renders differ by " + juce::String (dl, 2) + " LU, sample correlation " + juce::String (corr, 2)
               + juce::String::fromUTF8 (" — the plugin uses random start phases, drift or noise, or keeps state between renders. Deviations of that size come from the plugin, not from the settings (checked with a second render, +")
               + juce::String ((double) src.spread.getProperty ("extraSec", 0.0), 1) + " s)";
    }

    // Source into the answer: source file|mix, range, track
    void describeAnalysisSource (juce::DynamicObject& o, const AnalysisSource& src)
    {
        o.setProperty ("source", src.file.isEmpty() ? "mix" : "file");

        if (src.file.isNotEmpty())
            o.setProperty ("file", src.file);

        o.setProperty ("start", round3 (src.start));
        o.setProperty ("end", round3 (src.end));

        if (src.track >= 0)
            o.setProperty ("track", src.track);

        if (src.spread.isObject())
            o.setProperty ("renderSpread", src.spread);

        // Level of the source (mono sum) — for level matching against a stem
        // (field test 1k: six compareReference per round)
        if (! src.audio.samples.empty())
        {
            double sq = 0.0;

            for (auto x : src.audio.samples)
                sq += (double) x * x;

            o.setProperty ("rmsDb", std::round (10.0 * std::log10 (sq / (double) src.audio.samples.size() + 1.0e-12) * 10.0) / 10.0);
        }
    }

    // Grid for chords/groove: given (bpm, firstDownbeat in
    // source seconds, beatsPerBar) > project grid (source is the own
    // mix, tempo is known) > estimated. Field test 1c: detectKey on
    // the other stem estimated 171.5 BPM and counted the bars wrongly,
    // extractGroove was off by an eighth. Error text or "".
    juce::String analysisGrid (const juce::var& cmd, const AnalysisSource& src,
                               const analysis::Features& f, analysis::TempoResult& g, juce::String& from, bool followTempo)
    {
        g = {};

        if (cmd.hasProperty ("bpm") || cmd.hasProperty ("firstDownbeat"))
        {
            // Own mix: without bpm the project tempo applies (field test
            // 1m: compareStems {firstDownbeat} had no bpm field for it)
            const bool projectTempo = ! cmd.hasProperty ("bpm") && src.project.valid;

            if (! cmd.hasProperty ("bpm") && ! projectTempo)
                return "firstDownbeat needs bpm";

            const double bpm = projectTempo ? src.project.grid.bpm : (double) cmd.getProperty ("bpm", 0.0);
            const int bpb = (int) cmd.getProperty ("beatsPerBar", projectTempo ? src.project.grid.beatsPerBar : 4);
            const double d0 = (double) cmd.getProperty ("firstDownbeat", src.start) - src.start;

            if (bpm < 30.0 || bpm > 300.0 || bpb < 1 || bpb > 16)
                return "need bpm 30..300 and beatsPerBar 1..16";

            const double p = 60.0 / bpm;
            const double first = d0 - std::floor (d0 / p) * p;   // first beat >= 0

            for (double t = first; t < f.duration; t += p)
            {
                g.beats.push_back (t);

                if (std::abs (std::remainder (t - d0, p * bpb)) < p * 0.25)
                    g.downbeats.push_back (t);
            }

            g.bpm = bpm;
            g.beatsPerBar = bpb;
            from = "given";
        }
        else if (src.project.valid)
        {
            g = src.project.grid;
            from = "project";
        }
        else
        {
            g = followTempo ? analysis::detectTempoCurve (f) : analysis::detectTempo (f);
            from = "detected";
            return {};
        }

        g.valid = g.beats.size() >= 2;
        g.confidence = g.meterConfidence = 1.0;
        return {};
    }

    void shareGrid (juce::var& a, juce::var& b)
    {
        auto copy = [] (const juce::var& from, juce::var& to)
        {
            if (! from.isObject() || ! to.isObject() || ! from.hasProperty ("file") || ! to.hasProperty ("file")
                || ! from.hasProperty ("bpm") || to.hasProperty ("bpm") || to.hasProperty ("firstDownbeat"))
                return;

            auto* o = to.getDynamicObject();
            o->setProperty ("bpm", from.getProperty ("bpm", {}));

            if (from.hasProperty ("beatsPerBar"))
                o->setProperty ("beatsPerBar", from.getProperty ("beatsPerBar", {}));

            if (from.hasProperty ("firstDownbeat"))
                o->setProperty ("firstDownbeat", (double) to.getProperty ("start", 0.0)
                                                    + (double) from.getProperty ("firstDownbeat", 0.0) - (double) from.getProperty ("start", 0.0));
        };

        copy (a, b);
        copy (b, a);
    }

    void shareGrid (DawdContext& ctx, juce::var& a, juce::var& b, juce::StringArray& hints)
    {
        auto gridOf = [] (const juce::var& v) { return v.isObject() && v.hasProperty ("file") && v.hasProperty ("bpm"); };
        auto open = [] (const juce::var& v) { return v.isObject() && v.hasProperty ("file") && ! v.hasProperty ("bpm") && ! v.hasProperty ("firstDownbeat"); };

        for (auto [from, to, who] : { std::tuple<juce::var*, juce::var*, const char*> { &a, &b, "the reference" }, { &b, &a, "yours" } })
        {
            if (! gridOf (*from) || ! open (*to))
                continue;

            AnalysisSource src;

            if (loadAnalysisSource (ctx, *to, src).isNotEmpty())
                break;   // the analysis reports errors itself

            const auto t = analysis::detectTempo (analysis::computeFeatures (src.audio));
            const double given = (double) from->getProperty ("bpm", 0.0);

            if (t.valid && given > 0.0)
            {
                const double q = t.bpm / given;

                if (std::abs (q - 1.0) > 0.04 && std::abs (q - 2.0) > 0.08 && std::abs (q - 0.5) > 0.02)
                {
                    hints.add (juce::String (who) + " plays at about " + juce::String (t.bpm, 1) + juce::String::fromUTF8 (" BPM, the other side's grid has ")
                               + juce::String (given, 1) + juce::String::fromUTF8 (" BPM — not the same song section, so each side keeps its own grid; pass bpm + firstDownbeat for ")
                               + who + " if its detected grid is wrong");
                    break;
                }
            }

            shareGrid (a, b);
            break;
        }
    }

    // ── Source shorthand: a reference of the project instead of a file ──
    namespace
    {
        // Ops whose command takes file (the reference becomes the file)
        bool fileOp (const juce::String& op)
        {
            static const juce::StringArray ops { "analyze", "compareReference", "detectTempo", "extractGroove", "detectKey",
                                                 "describeVoice", "describeTimbre", "describeDrums", "analyzeStructure",
                                                 "analyzeHarmony", "findRepeats", "audioToMidi", "addMidiFromAudio",
                                                 "separateStems", "describeLayers", "compareClasses", "clipSpectrum" };
            return ops.contains (op);
        }

        // Ops whose reference is the other side ({file, …} or a path)
        bool sideOp (const juce::String& op)
        {
            static const juce::StringArray ops { "compareVoice", "compareDrums", "compareStems", "compareSeparated", "matchSound", "tuneSound" };
            return ops.contains (op);
        }

        // One object with reference (string) → file, grid; source picks a
        // stem; mark (m<N>) brings source and range of the mark.
        // referenceRange: the range of the reference is referenceStart/
        // referenceEnd (compareReference, compareClasses: start/end are the song)
        juce::String resolveOne (DawdContext& ctx, const juce::String& op, juce::DynamicObject& o, bool referenceRange)
        {
            juce::String error;
            juce::var ref, mark;

            if (o.hasProperty ("reference"))
            {
                ref = findReference (ctx, o.getProperty ("reference"), error);

                if (ref.isVoid())
                    return error;
            }

            if (o.hasProperty ("mark"))
            {
                const auto id = o.getProperty ("mark").toString().trim();
                auto owner = findReferenceMark (ctx, id, mark, error);

                if (owner.isVoid())
                    return error;

                if (ref.isVoid())
                    ref = owner;
                else if (ref.getProperty ("id", {}) != owner.getProperty ("id", {}))
                    return "mark " + id + " belongs to reference \"" + owner.getProperty ("name", {}).toString() + "\", not \""
                         + ref.getProperty ("name", {}).toString() + "\"";
            }

            if (o.hasProperty ("file"))
                return o.hasProperty ("reference") ? "reference and file together: give one of them" : "mark and file together: give one of them";

            const auto name = ref.getProperty ("name", {}).toString();
            auto source = o.hasProperty ("source") ? o.getProperty ("source").toString().trim().toLowerCase()
                        : mark.isObject() ? mark.getProperty ("source", "mix").toString() : juce::String ("mix");
            juce::String file;

            if (source == "mix")
            {
                file = ref.getProperty ("file", {}).toString();

                if ((bool) ref.getProperty ("missing", false))
                    return "the file of reference \"" + name + "\" is missing: " + file;
            }
            else if (ref.getProperty ("stems", {}).hasProperty (source))
            {
                file = ref.getProperty ("stemFiles", {}).getProperty (source, {}).toString();

                if (file.isEmpty())
                    return "the " + source + " stem of reference \"" + name + "\" is not separated yet: separateStems {reference: \""
                         + name + "\"} once (whole song, kept in the stem cache)";
            }
            else
                return "unknown source: " + source + " (mix, vocals, bass, drums or other)";

            o.removeProperty ("reference");
            o.removeProperty ("mark");
            o.removeProperty ("source");
            o.setProperty ("file", file);

            // The range of the mark, unless the command brings its own
            if (mark.isObject())
            {
                const juce::Identifier sk (referenceRange ? "referenceStart" : "start"), ek (referenceRange ? "referenceEnd" : "end");

                if (! o.hasProperty (sk) && ! o.hasProperty (ek))
                {
                    o.setProperty (sk, mark.getProperty ("start", {}));
                    o.setProperty (ek, mark.getProperty ("end", {}));
                }
            }

            // The stored grid of the reference, unless the command brings
            // its own; detectTempo measures it instead of repeating it
            auto grid = ref.getProperty ("grid", {});

            if (grid.isObject() && op != "detectTempo" && ! o.hasProperty ("bpm") && ! o.hasProperty ("firstDownbeat"))
                for (auto k : { "bpm", "firstDownbeat", "beatsPerBar" })
                    o.setProperty (k, grid.getProperty (k, {}));

            return {};
        }

        bool hasRefKey (const juce::var& v)
        {
            return v.isObject() && (v.getProperty ("reference", {}).isString() || v.getProperty ("mark", {}).isString());
        }
    }

    bool usesReferenceShorthand (const juce::String& op, const juce::var& cmd)
    {
        if (! cmd.isObject() || ! (fileOp (op) || sideOp (op)))
            return false;

        if (hasRefKey (cmd))
            return true;

        for (auto& p : cmd.getDynamicObject()->getProperties())
        {
            if (hasRefKey (p.value))
                return true;

            if (auto* a = p.value.getArray())
                for (auto& x : *a)
                    if (hasRefKey (x))
                        return true;
        }

        return false;
    }

    juce::String resolveReferenceShorthand (DawdContext& ctx, const juce::String& op, juce::var& cmd)
    {
        if (! usesReferenceShorthand (op, cmd))
            return {};

        auto* top = cmd.getDynamicObject();

        // The other side as a string: a reference of the project becomes
        // {file, grid}; matchSound/tuneSound also take a path there
        // A mark at the top of these belongs to the other side too
        if (sideOp (op) && hasRefKey (cmd) && ! top->getProperty ("reference").isObject())
        {
            const auto key = top->getProperty ("reference").toString();
            const bool withMark = top->hasProperty ("mark");
            juce::String error;

            if (withMark || ! findReference (ctx, key, error).isVoid())
            {
                juce::var side (new juce::DynamicObject());

                if (top->hasProperty ("reference"))
                    side.getDynamicObject()->setProperty ("reference", key);

                if (withMark)
                    side.getDynamicObject()->setProperty ("mark", top->getProperty ("mark"));

                top->removeProperty ("mark");

                if (auto e = resolveOne (ctx, op, *side.getDynamicObject(), false); e.isNotEmpty())
                    return e;

                top->setProperty ("reference", side);
            }
            else if (! key.containsChar ('/'))
                return error;
        }
        else if (fileOp (op) && hasRefKey (cmd))
        {
            if (auto e = resolveOne (ctx, op, *top, op == "compareReference" || op == "compareClasses"); e.isNotEmpty())
                return e;
        }

        for (auto& p : top->getProperties())
        {
            if (hasRefKey (p.value))
                if (auto e = resolveOne (ctx, op, *p.value.getDynamicObject(), false); e.isNotEmpty())
                    return p.name.toString() + ": " + e;

            if (auto* a = p.value.getArray())
                for (auto& x : *a)
                    if (hasRefKey (x))
                        if (auto e = resolveOne (ctx, op, *x.getDynamicObject(), false); e.isNotEmpty())
                            return p.name.toString() + ": " + e;
        }

        return {};
    }

    // Bar/beat (1-based) of a time via the beat list (follows the
    // tempo); before the first downbeat negative or 0 (pickup)
    std::pair<int, int> barBeatAt (const analysis::TempoResult& g, double t)
    {
        auto nearest = [&g] (double x)
        {
            size_t best = 0;

            for (size_t i = 1; i < g.beats.size(); ++i)
                if (std::abs (g.beats[i] - x) < std::abs (g.beats[best] - x))
                    best = i;

            return (int) best;
        };

        // With a tempo curve its bars count, not the number of tracked beats
        const int beatsIn = g.curve.empty() ? nearest (t) - nearest (g.downbeats.front())
                                            : (int) std::round ((g.barAt (g.beats[(size_t) nearest (t)]) - 1.0) * g.beatsPerBar);
        const int bar = (int) std::floor ((double) beatsIn / g.beatsPerBar);
        return { bar + 1, beatsIn - bar * g.beatsPerBar + 1 };
    }
}
