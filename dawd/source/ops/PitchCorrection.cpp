#include "Ops.h"
#include "AnalysisSource.h"
#include "../ClipAlias.h"
#include "../Ara.h"
#include "../EngineHelpers.h"
#include "../Origins.h"
#include "../PitchCorrection.h"
#include "../Progress.h"
#include "../Transcription.h"

#include <map>
#include <memory>
#include <mutex>

// Pitch correction in audio (2026-12-11, family processing; decision
// 2026-12-11, pitch correction approach). analyzePitch {track, name} |
// {file} shows the notes of a monophonic audio clip with their measured
// pitch (read-only); correctPitch {track, name, notes, shift?, snap?,
// flatten?, scale?, reset?} | {track, name, clear: true} edits them.
//
// The edits are data on the clip: child DAWDPITCH {source (file before the
// first correction), file (the rendered one), scale} with one NOTE {start,
// end, center, pitch, shift, snap, flatten} per edited note (seconds of the
// file). Every change renders the whole source file again with all edits
// (Rubber Band R3, formants preserved; PitchCorrection.h) to
// media/<clip>-pitch<n>.wav and the clip plays it. The rendered file is as
// long as the source, so offset, length, loop, warp markers, reverse and
// tempo stay as they are. clear: true gives the clip its source back.
namespace dawd
{
    const juce::Identifier pitchTreeId ("DAWDPITCH");

    namespace
    {
        const juce::Identifier noteId ("NOTE");

        struct PitchAnalysis
        {
            pitchcorr::Curve curve;
            std::vector<pitchcorr::Note> notes;
            double length = 0.0;   // seconds of the file
        };

        // Analysis per file (path, size, time) — the UI asks again after
        // every edit, the source does not change. Filled by a job too.
        struct PitchCache
        {
            static juce::String keyOf (const juce::File& file)
            {
                return file.getFullPathName() + "|" + juce::String (file.getSize()) + "|"
                       + juce::String (file.getLastModificationTime().toMilliseconds());
            }

            std::shared_ptr<PitchAnalysis> find (const juce::String& key)
            {
                const std::lock_guard<std::mutex> sl (lock);
                auto it = entries.find (key);
                return it != entries.end() ? it->second : nullptr;
            }

            void add (const juce::String& key, std::shared_ptr<PitchAnalysis> a)
            {
                const std::lock_guard<std::mutex> sl (lock);

                if (entries.size() > 8)
                    entries.clear();

                entries[key] = std::move (a);
            }

            std::mutex lock;
            std::map<juce::String, std::shared_ptr<PitchAnalysis>> entries;
        };

        PitchCache& pitchCache()
        {
            static PitchCache cache;
            return cache;
        }

        std::unique_ptr<juce::AudioFormatReader> openPitchFile (DawdContext& ctx, const juce::File& file, juce::String& err)
        {
            if (err = transcription::available(); err.isNotEmpty())
                return {};

            std::unique_ptr<juce::AudioFormatReader> reader (te::AudioFileUtils::createReaderFor (*ctx.engine, file));

            if (reader == nullptr)
                err = file.existsAsFile() ? "cannot read audio file: " + file.getFileName() : "audio file missing: " + file.getFullPathName();

            return reader;
        }

        // On any thread
        std::shared_ptr<PitchAnalysis> analyse (juce::AudioFormatReader& reader, const juce::File& file, juce::String& err)
        {
            const auto key = PitchCache::keyOf (file);

            if (auto known = pitchCache().find (key))   // two jobs for the same file
                return known;

            auto a = std::make_shared<PitchAnalysis>();
            a->length = (double) reader.lengthInSamples / reader.sampleRate;
            auto mono = progress::part (0.0, 0.05, [&] { return transcription::loadResampled (reader, 0, reader.lengthInSamples, 16000.0, 1); });

            if (mono.empty())
            {
                err = "cannot read audio file: " + file.getFileName();
                return {};
            }

            a->curve = progress::part (0.05, 0.6, [&] { return pitchcorr::track (mono[0], 16000.0); });
            auto audio22k = progress::part (0.6, 0.65, [&] { return transcription::loadMono22k (reader, 0, reader.lengthInSamples); });
            auto found = progress::part (0.65, 0.98, [&] { return transcription::transcribe (audio22k, {}, err); });

            if (err.isNotEmpty())
                return {};

            std::vector<pitchcorr::Note> notes;

            for (auto& n : found)
                notes.push_back ({ n.start, n.end, 0.0, n.pitch, 0.0 });

            a->notes = pitchcorr::fitNotes (a->curve, notes);
            pitchCache().add (key, a);
            return a;
        }

        std::shared_ptr<PitchAnalysis> analyse (DawdContext& ctx, const juce::File& file, juce::String& err)
        {
            if (auto known = pitchCache().find (PitchCache::keyOf (file)))
                return known;

            auto reader = openPitchFile (ctx, file, err);
            return reader != nullptr ? analyse (*reader, file, err) : nullptr;
        }

        juce::File pitchSourceOf (const te::AudioClipBase& ac)
        {
            auto p = ac.state.getChildWithName (pitchTreeId);
            return p.isValid() ? juce::File (p.getProperty ("source").toString()) : unwarpedFile (ac);
        }

        juce::String noteName (int midi)
        {
            static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
            return juce::String (names[((midi % 12) + 12) % 12]) + juce::String (midi / 12 - 1);
        }

        double r2 (double v) { return std::round (v * 100.0) / 100.0; }
        double r3 (double v) { return std::round (v * 1000.0) / 1000.0; }

        // Edits stored on the clip, by index of the analysed note (the
        // NOTE whose start is that of the note)
        std::map<int, pitchcorr::Edit> editsOf (const juce::ValueTree& stored, const PitchAnalysis& a)
        {
            std::map<int, pitchcorr::Edit> out;

            for (auto n : stored)
            {
                if (! n.hasType (noteId))
                    continue;

                const double start = n.getProperty ("start", 0.0);

                for (int i = 0; i < (int) a.notes.size(); ++i)
                    if (std::abs (a.notes[(size_t) i].start - start) < 0.02)
                    {
                        auto& e = out[i];
                        e.start = a.notes[(size_t) i].start;
                        e.end = a.notes[(size_t) i].end;
                        e.center = a.notes[(size_t) i].center;
                        e.shift = n.getProperty ("shift", 0.0);
                        e.snap = n.getProperty ("snap", 0.0);
                        e.flatten = n.getProperty ("flatten", 0.0);
                    }
            }

            return out;
        }

        juce::String scaleOf (const te::AudioClipBase& ac)
        {
            auto p = ac.state.getChildWithName (pitchTreeId);
            return p.isValid() ? p.getProperty ("scale", "chromatic").toString() : juce::String ("chromatic");
        }

        juce::var editVar (const pitchcorr::Edit& e)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("shift", r2 (e.shift));
            o->setProperty ("snap", r2 (e.snap));
            o->setProperty ("flatten", r2 (e.flatten));
            return juce::var (o);
        }

        juce::var noteVar (int i, const pitchcorr::Note& n, const pitchcorr::Edit* e, const std::vector<int>& classes)
        {
            const int nearest = (int) std::lround (n.center);
            auto* o = new juce::DynamicObject();
            o->setProperty ("note", i);
            o->setProperty ("start", r3 (n.start));
            o->setProperty ("end", r3 (n.end));
            o->setProperty ("pitch", nearest);
            o->setProperty ("name", noteName (nearest));
            o->setProperty ("center", r2 (n.center));
            o->setProperty ("cents", (int) std::lround ((n.center - nearest) * 100.0));
            o->setProperty ("drift", r2 (n.drift));

            if (e != nullptr)
            {
                const double t = pitchcorr::targetOf (*e, classes);
                o->setProperty ("target", r2 (t));
                o->setProperty ("targetName", noteName ((int) std::lround (t)));
                o->setProperty ("edit", editVar (*e));
            }
            else
            {
                o->setProperty ("target", r2 (n.center));
            }

            return juce::var (o);
        }

        void setClipFile (DawdContext& ctx, te::AudioClipBase& ac, const juce::File& f)
        {
            ac.getSourceFileReference().setToFile (f, te::SourceFileReference::PathStyle::chooseBest, true);
            ctx.engine->getAudioFileManager().validateFile (te::AudioFile (*ctx.engine, f), true);
        }

        juce::File pitchFileFor (DawdContext& ctx, const juce::String& clipName)
        {
            auto editFile = ctx.edit->editFileRetriever ? ctx.edit->editFileRetriever() : juce::File();
            auto dir = editFile != juce::File() ? editFile.getSiblingFile ("media")
                                                : juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("dawd-media");
            dir.createDirectory();
            return dir.getNonexistentChildFile (juce::File::createLegalFileName (clipName) + "-pitch", ".wav", false);
        }

        bool isNumber (const juce::var& v) { return v.isDouble() || v.isInt() || v.isInt64(); }

        // Clip of {track, name}: audio clip or error text
        te::AudioClipBase* audioClipOf (DawdContext& ctx, const juce::var& cmd, const char* op, juce::String& err)
        {
            auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
            auto name = cmd.getProperty ("name", {}).toString();
            auto tracks = userTracks (*ctx.edit);

            if (trackIndex < 0 || trackIndex >= tracks.size())
            {
                err = "no such track";
                return nullptr;
            }

            auto* clip = findClipByName (*tracks[trackIndex], name);
            auto* ac = dynamic_cast<te::AudioClipBase*> (clip);

            if (clip == nullptr)
                err = "no such clip: " + name;
            else if (ac == nullptr)
                err = "not an audio clip: " + name + " - " + op + " works on audio (MIDI notes are edited in the piano roll)";

            return ac;
        }
    }

    bool isPitchCorrected (const te::AudioClipBase& ac)
    {
        return ac.state.getChildWithName (pitchTreeId).isValid();
    }

    juce::var clipPitchOf (const te::AudioClipBase& ac)
    {
        auto p = ac.state.getChildWithName (pitchTreeId);

        if (! p.isValid())
            return {};

        int edits = 0;

        for (auto n : p)
            edits += n.hasType (noteId) ? 1 : 0;

        auto* o = new juce::DynamicObject();
        o->setProperty ("edits", edits);
        o->setProperty ("scale", p.getProperty ("scale", "chromatic"));
        o->setProperty ("original", p.getProperty ("source"));
        o->setProperty ("file", p.getProperty ("file"));
        return juce::var (o);
    }

    // What the answer needs from the clip, read before the analysis (which may
    // run in a job)
    struct PitchClip
    {
        bool present = false, reversed = false;
        juce::ValueTree stored;               // copy of DAWDPITCH
        juce::String scale { "chromatic" }, name;
        int track = -1;
        double length = 0.0;
        std::vector<double> sourceTimes;      // per step of the curve
    };

    static double curveStep (double length) { return juce::jmax (0.01, length / 2000.0); }

    static juce::var pitchResult (const PitchAnalysis& a, const PitchClip& clip, const juce::File& file)
    {
        const auto edits = editsOf (clip.stored, a);
        const auto classes = pitchcorr::scaleClasses (clip.scale);
        juce::Array<juce::var> notes;

        for (int i = 0; i < (int) a.notes.size(); ++i)
        {
            auto it = edits.find (i);
            notes.add (noteVar (i, a.notes[(size_t) i], it != edits.end() ? &it->second : nullptr, classes));
        }

        // Curve and spans along the clip (or the file): one point per step
        std::vector<pitchcorr::Edit> list;

        for (auto& [i, e] : edits)
            list.push_back (e);

        const auto shift = pitchcorr::shiftCurve (a.curve, list, classes);
        const double len = clip.present ? clip.length : a.length;
        const double step = curveStep (len);
        juce::Array<juce::var> curve, corrected, spans;
        int spanNote = -1;
        double spanStart = 0.0;

        auto closeSpan = [&] (double t)
        {
            if (spanNote >= 0)
            {
                auto* o = new juce::DynamicObject();
                o->setProperty ("note", spanNote);
                o->setProperty ("start", r3 (spanStart));
                o->setProperty ("end", r3 (t));
                spans.add (juce::var (o));
            }
        };

        for (int k = 0; k * step < len; ++k)
        {
            const double t = k * step;
            double s = clip.present ? clip.sourceTimes[(size_t) k] : t;

            if (clip.reversed)
                s = a.length - s;

            const float m = a.curve.at (s);
            const auto fi = (long) std::lround (s / a.curve.hop);
            const float sh = fi >= 0 && fi < (long) shift.size() ? shift[(size_t) fi] : 0.0f;
            curve.add (r2 (m));
            corrected.add (m > 0.0f ? r2 (m + sh) : 0.0);

            int note = -1;

            for (int i = 0; i < (int) a.notes.size(); ++i)
                if (s >= a.notes[(size_t) i].start && s < a.notes[(size_t) i].end)
                    note = i;

            if (note != spanNote)
            {
                closeSpan (t);
                spanNote = note;
                spanStart = t;
            }
        }

        closeSpan (len);

        auto* c = new juce::DynamicObject();
        c->setProperty ("step", r3 (step));
        c->setProperty ("midi", curve);

        if (clip.present)
            c->setProperty ("corrected", corrected);

        auto res = resultObj (true, { { "notes", notes }, { "spans", spans }, { "curve", juce::var (c) },
                                      { "scale", clip.scale }, { "file", file.getFullPathName() },
                                      { "length", r3 (a.length) } });

        if (clip.present)
        {
            res.getDynamicObject()->setProperty ("track", clip.track);
            res.getDynamicObject()->setProperty ("name", clip.name);
            res.getDynamicObject()->setProperty ("corrected", clip.stored.isValid());
        }

        if (notes.isEmpty())
            res.getDynamicObject()->setProperty ("hint", "no notes found - pitch correction works on a monophonic line (voice, lead, bass)");

        return res;
    }

    // analyzePitch {track, name} | {file}: notes (seconds of the file),
    // spans of the notes in the clip (seconds from the clip start, as it
    // plays) and the pitch curve; with a clip also the edits and the
    // corrected curve. Read-only.
    juce::var opAnalyzePitch (DawdContext& ctx, const juce::var& cmd)
    {
        juce::File file;
        te::AudioClipBase* ac = nullptr;
        juce::String err;

        if (cmd.hasProperty ("file"))
        {
            auto path = cmd.getProperty ("file", {}).toString();
            file = juce::File (juce::File::isAbsolutePath (path) ? path : juce::String());

            if (path.isEmpty() || ! file.existsAsFile())
                return resultObj (false, { { "error", "no such file: " + path } });
        }
        else
        {
            if (ctx.edit == nullptr || ! cmd.hasProperty ("name"))
                return resultObj (false, { { "error", "need {track, name} (an audio clip) or {file} (an absolute path)" } });

            ac = audioClipOf (ctx, cmd, "analyzePitch", err);

            if (ac == nullptr)
                return resultObj (false, { { "error", err } });

            file = pitchSourceOf (*ac);
        }

        if (auto e = blockedFileError (ctx, file); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        PitchClip clip;

        if (ac != nullptr)
        {
            clip.present = true;
            clip.reversed = ac->getIsReversed();
            clip.stored = ac->state.getChildWithName (pitchTreeId).createCopy();
            clip.scale = scaleOf (*ac);
            clip.name = ac->getName();
            clip.track = (int) (double) cmd.getProperty ("track", -1.0);
            clip.length = ac->getPosition().getLength().inSeconds();
            const double step = curveStep (clip.length);

            for (int k = 0; k * step < clip.length; ++k)
                clip.sourceTimes.push_back (clipSourceTime (*ac, k * step));
        }

        if (auto known = pitchCache().find (PitchCache::keyOf (file)))
            return pitchResult (*known, clip, file);

        std::shared_ptr<juce::AudioFormatReader> reader = openPitchFile (ctx, file, err);

        if (reader == nullptr)
            return resultObj (false, { { "error", err } });

        auto work = [reader, clip, file]
        {
            juce::String e;
            auto a = analyse (*reader, file, e);
            return a != nullptr ? pitchResult (*a, clip, file) : resultObj (false, { { "error", e } });
        };

        return inBackground (cmd, (double) reader->lengthInSamples / reader->sampleRate) ? startAnalysisJob (ctx, "analyzePitch", std::move (work))
                                                                                       : work();
    }

    // correctPitch {track, name, notes: [index …] | "all", shift?, snap?,
    // flatten?, scale?, reset?} | {track, name, clear: true}
    juce::var opCorrectPitch (DawdContext& ctx, const juce::var& cmd)
    {
        juce::String err;
        auto* ac = audioClipOf (ctx, cmd, "correctPitch", err);

        if (ac == nullptr)
            return resultObj (false, { { "error", err } });

        const auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        const auto name = ac->getName();
        auto tracks = userTracks (*ctx.edit);
        auto* track = tracks[trackIndex];
        auto* group = laneGroupOf (*track) != nullptr ? laneGroupOf (*track) : track;

        if (auto e = frozenTrackError (ctx, tracks.indexOf (group)); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        if (auto e = araClipError (*ac); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        if (isClipProcessed (*ac))
            return resultObj (false, { { "error", "clip is processed (processClip) - correct the pitch before processClip, or processClip clear: true first" } });

        AliasEdit alias (*ac);
        juce::StringArray linked;
        auto params = new juce::DynamicObject();
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", name);

        if ((bool) cmd.getProperty ("clear", false))
        {
            if (! isPitchCorrected (*ac))
                return resultObj (false, { { "error", "clip has no pitch correction to clear" } });

            const juce::File source (ac->state.getChildWithName (pitchTreeId).getProperty ("source").toString());
            ac->state.removeChild (ac->state.getChildWithName (pitchTreeId), nullptr);
            setClipFile (ctx, *ac, source);
            linked = alias.apply();
            saveCurrentEdit (ctx);
            params->setProperty ("clear", true);
            recordNodeAction (ctx, "process", "correctPitch", juce::var (params));
            auto res = resultObj (true, { { "track", trackIndex }, { "name", name }, { "corrected", false },
                                      { "file", source.getFullPathName() } });
            addLinked (res, linked);
            return res;
        }

        // Fields: each optional, at least one
        auto field = [&] (const char* key, double lo, double hi, double& out) -> juce::String
        {
            if (! cmd.hasProperty (key))
                return {};

            auto v = cmd.getProperty (key, {});

            if (! isNumber (v) || (double) v < lo || (double) v > hi)
                return juce::String (key) + " must be a number " + juce::String (lo) + ".." + juce::String (hi);

            out = v;
            return {};
        };

        double shift = 0.0, snap = 0.0, flatten = 0.0;

        for (auto e : { field ("shift", -24.0, 24.0, shift), field ("snap", 0.0, 1.0, snap), field ("flatten", 0.0, 1.0, flatten) })
            if (e.isNotEmpty())
                return resultObj (false, { { "error", e + " (shift in semitones, snap and flatten as amount 0..1)" } });

        const bool reset = (bool) cmd.getProperty ("reset", false);
        const bool hasFields = cmd.hasProperty ("shift") || cmd.hasProperty ("snap") || cmd.hasProperty ("flatten");

        if (! reset && ! hasFields && ! cmd.hasProperty ("scale"))
            return resultObj (false, { { "error", "need shift, snap, flatten, scale or reset: true (or clear: true)" } });

        if (reset && hasFields)
            return resultObj (false, { { "error", "reset: true takes no shift, snap or flatten" } });

        auto scale = cmd.hasProperty ("scale") ? cmd.getProperty ("scale", {}).toString().trim() : scaleOf (*ac);
        const auto classes = pitchcorr::scaleClasses (scale);

        if (classes.empty())
            return resultObj (false, { { "error", "unknown scale: " + scale + " - chromatic or <root> major|minor, e.g. \"A minor\", \"Eb major\"" } });

        const auto source = pitchSourceOf (*ac);

        if (auto e = blockedFileError (ctx, source); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        auto a = analyse (ctx, source, err);

        if (a == nullptr)
            return resultObj (false, { { "error", err } });

        // Notes: list of indexes or "all"; with only a scale none needed
        std::vector<int> which;
        auto notesVar = cmd.getProperty ("notes", {});

        if (notesVar.toString() == "all" && ! notesVar.isArray())
        {
            for (int i = 0; i < (int) a->notes.size(); ++i)
                which.push_back (i);
        }
        else if (auto* arr = notesVar.getArray())
        {
            for (auto& v : *arr)
            {
                const int i = isNumber (v) ? (int) v : -1;

                if (i < 0 || i >= (int) a->notes.size() || ! juce::approximatelyEqual ((double) i, isNumber (v) ? (double) v : -1.0))
                    return resultObj (false, { { "error", "no such note: " + v.toString() + " (" + juce::String ((int) a->notes.size())
                                                          + " notes, index from analyzePitch)" } });

                which.push_back (i);
            }
        }
        else if (cmd.hasProperty ("notes") || reset || hasFields)
        {
            return resultObj (false, { { "error", "notes must be a list of note indexes (analyzePitch) or \"all\"" } });
        }

        if (which.empty() && (reset || hasFields))
            return resultObj (false, { { "error", "notes is empty" } });

        auto edits = editsOf (ac->state.getChildWithName (pitchTreeId), *a);

        for (int i : which)
        {
            if (reset)
            {
                edits.erase (i);
                continue;
            }

            auto& n = a->notes[(size_t) i];
            auto& e = edits[i];
            e.start = n.start;
            e.end = n.end;
            e.center = n.center;

            if (cmd.hasProperty ("shift"))   e.shift = shift;
            if (cmd.hasProperty ("snap"))    e.snap = snap;
            if (cmd.hasProperty ("flatten")) e.flatten = flatten;
        }

        for (auto it = edits.begin(); it != edits.end();)
        {
            const auto& e = it->second;
            it = std::abs (e.shift) < 1.0e-6 && e.snap <= 0.0 && e.flatten <= 0.0 ? edits.erase (it) : std::next (it);
        }

        juce::Array<juce::var> noteIds;

        for (int i : which)
            noteIds.add (i);

        params->setProperty ("notes", noteIds);

        for (auto key : { "shift", "snap", "flatten", "reset", "scale" })
            if (cmd.hasProperty (key))
                params->setProperty (key, cmd.getProperty (key, {}));

        // No edit left: the clip plays its source again
        if (edits.empty())
        {
            if (isPitchCorrected (*ac))
            {
                ac->state.removeChild (ac->state.getChildWithName (pitchTreeId), nullptr);
                setClipFile (ctx, *ac, source);
                linked = alias.apply();
                saveCurrentEdit (ctx);
                recordNodeAction (ctx, "process", "correctPitch", juce::var (params));
            }

            auto res = resultObj (true, { { "track", trackIndex }, { "name", name }, { "corrected", false }, { "edits", 0 },
                                      { "scale", scale }, { "file", source.getFullPathName() } });
            addLinked (res, linked);
            return res;
        }

        std::unique_ptr<juce::AudioFormatReader> reader (te::AudioFileUtils::createReaderFor (*ctx.engine, source));

        if (reader == nullptr)
            return resultObj (false, { { "error", "cannot read audio file: " + source.getFullPathName() } });

        std::vector<pitchcorr::Edit> list;

        for (auto& [i, e] : edits)
            list.push_back (e);

        const auto started = juce::Time::getMillisecondCounterHiRes();
        const auto dest = pitchFileFor (ctx, name);

        if (auto e = pitchcorr::render (*reader, a->curve, pitchcorr::shiftCurve (a->curve, list, classes), dest); e.isNotEmpty())
        {
            dest.deleteFile();
            return resultObj (false, { { "error", e } });
        }

        const double renderSec = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
        recordOrigins (dest, { source.getFullPathName() });   // licence block

        // Data on the clip: replace the child
        ac->state.removeChild (ac->state.getChildWithName (pitchTreeId), nullptr);
        juce::ValueTree p (pitchTreeId);
        p.setProperty ("source", source.getFullPathName(), nullptr);
        p.setProperty ("file", dest.getFullPathName(), nullptr);
        p.setProperty ("scale", scale, nullptr);

        for (auto& [i, e] : edits)
        {
            juce::ValueTree n (noteId);
            n.setProperty ("start", e.start, nullptr);
            n.setProperty ("end", e.end, nullptr);
            n.setProperty ("center", e.center, nullptr);
            n.setProperty ("pitch", a->notes[(size_t) i].pitch, nullptr);
            n.setProperty ("shift", e.shift, nullptr);
            n.setProperty ("snap", e.snap, nullptr);
            n.setProperty ("flatten", e.flatten, nullptr);
            p.appendChild (n, nullptr);
        }

        setClipFile (ctx, *ac, dest);
        ac->state.appendChild (p, nullptr);
        linked = alias.apply();
        saveCurrentEdit (ctx);
        recordNodeAction (ctx, "process", "correctPitch", juce::var (params));

        juce::Array<juce::var> changed;

        for (int i : which)
        {
            auto it = edits.find (i);
            changed.add (noteVar (i, a->notes[(size_t) i], it != edits.end() ? &it->second : nullptr, classes));
        }

        auto res = resultObj (true, { { "track", trackIndex }, { "name", name }, { "corrected", true },
                                  { "edits", (int) edits.size() }, { "scale", scale }, { "notes", changed },
                                  { "file", dest.getFullPathName() }, { "original", source.getFullPathName() },
                                  { "renderSec", r3 (renderSec) } });
        addLinked (res, linked);
        return res;
    }
}
