#include "Ops.h"
#include "AnalysisSource.h"
#include "../Ara.h"
#include "../AudioRepair.h"
#include "../ClipAlias.h"
#include "../EngineHelpers.h"
#include "../Origins.h"
#include "../Progress.h"

#include <map>
#include <memory>
#include <mutex>

// Repair of an audio clip from its surroundings (2026-12-26, family
// processing; decision 2026-12-26, audio repair on the clip). findClicks
// {track, name, sensitivity?} | {file, sensitivity?} lists the clicks and,
// for a clip, its repaired regions (read-only); repairClip {track, name}
// with clicks (true | [index] | false, sensitivity?), start/end (seconds from
// the clip start) with fLow?/fHigh?, remove: [region] or clear: true.
//
// The repairs are data on the clip: child DAWDREPAIR {source (file before the
// first repair), file (the rendered one), clicks ("start:end …" in samples of
// the file), sensitivity} with one REGION {id, start, end, fLow, fHigh} per
// region (seconds of the file, Hz, 0 = open). Every change renders the source
// again with all repairs (clicks first, then the regions in their order) to
// media/<clip>-repair<n>.wav, as long as the source, so offset, length, loop,
// warp markers, reverse and tempo stay as they are. Repairs come before pitch
// correction and clip FX.
namespace dawd
{
    const juce::Identifier repairTreeId ("DAWDREPAIR");

    namespace
    {
        const juce::Identifier regionId ("REGION");
        constexpr double maxRegion = 5.0;   // seconds
        constexpr int maxListed = 500;      // clicks in one answer

        using Click = repair::Click;

        struct Audio
        {
            juce::AudioBuffer<float> samples;
            double sampleRate = 44100.0;
            double length() const { return samples.getNumSamples() / sampleRate; }
        };

        std::unique_ptr<juce::AudioFormatReader> openAudio (DawdContext& ctx, const juce::File& file, juce::String& err)
        {
            std::unique_ptr<juce::AudioFormatReader> reader (te::AudioFileUtils::createReaderFor (*ctx.engine, file));

            if (reader == nullptr)
                err = file.existsAsFile() ? "cannot read audio file: " + file.getFileName() : "audio file missing: " + file.getFullPathName();
            else if (reader->lengthInSamples > 1800.0 * reader->sampleRate)
            {
                err = "audio file longer than 30 minutes: " + file.getFileName();
                reader = nullptr;
            }

            return reader;
        }

        std::unique_ptr<Audio> readAudio (juce::AudioFormatReader& reader)
        {
            auto a = std::make_unique<Audio>();
            a->sampleRate = reader.sampleRate;
            const int n = (int) reader.lengthInSamples;
            a->samples.setSize ((int) reader.numChannels, n);

            for (int pos = 0; pos < n; pos += 1 << 20)
            {
                progress::at ((double) pos / n);
                reader.read (&a->samples, pos, juce::jmin (1 << 20, n - pos), pos, true, true);
            }

            return a;
        }

        std::unique_ptr<Audio> readAudio (DawdContext& ctx, const juce::File& file, juce::String& err)
        {
            auto reader = openAudio (ctx, file, err);
            return reader != nullptr ? readAudio (*reader) : nullptr;
        }

        // Clicks per file (path, size, time) and sensitivity — the source does
        // not change with the repairs. Filled by a job too.
        struct ClickCache
        {
            static juce::String keyOf (const juce::File& file, double sensitivity)
            {
                return file.getFullPathName() + "|" + juce::String (file.getSize()) + "|"
                       + juce::String (file.getLastModificationTime().toMilliseconds()) + "|" + juce::String (sensitivity, 3);
            }

            bool find (const juce::String& key, std::vector<Click>& out)
            {
                const std::lock_guard<std::mutex> sl (lock);
                auto it = entries.find (key);

                if (it == entries.end())
                    return false;

                out = it->second;
                return true;
            }

            void add (const juce::String& key, const std::vector<Click>& clicks)
            {
                const std::lock_guard<std::mutex> sl (lock);

                if (entries.size() > 16)
                    entries.clear();

                entries[key] = clicks;
            }

            std::mutex lock;
            std::map<juce::String, std::vector<Click>> entries;
        };

        ClickCache& clickCache()
        {
            static ClickCache cache;
            return cache;
        }

        std::vector<Click> clicksOf (const juce::File& file, const Audio& a, double sensitivity)
        {
            const auto key = ClickCache::keyOf (file, sensitivity);
            std::vector<Click> found;

            if (! clickCache().find (key, found))
            {
                found = repair::findClicks (a.samples, a.sampleRate, sensitivity);
                clickCache().add (key, found);
            }

            return found;
        }

        juce::ValueTree repairOf (const te::AudioClipBase& ac) { return ac.state.getChildWithName (repairTreeId); }

        juce::File repairSourceOf (const te::AudioClipBase& ac)
        {
            auto r = repairOf (ac);
            return r.isValid() ? juce::File (r.getProperty ("source").toString()) : unwarpedFile (ac);
        }

        std::vector<Click> storedClicks (const juce::ValueTree& r)
        {
            std::vector<Click> out;

            for (auto& s : juce::StringArray::fromTokens (r.getProperty ("clicks").toString(), " ", {}))
                if (s.isNotEmpty())
                    out.push_back ({ s.upToFirstOccurrenceOf (":", false, false).getIntValue(),
                                     s.fromFirstOccurrenceOf (":", false, false).getIntValue(), 0.0 });

            return out;
        }

        double r3 (double v) { return std::round (v * 1000.0) / 1000.0; }
        bool isNumber (const juce::var& v) { return v.isDouble() || v.isInt() || v.isInt64(); }

        // Seconds of the clip (as it plays) <-> seconds of the source file:
        // tempo, warp, loop, reverse. Clip time as a table, for the way back
        struct ClipMap
        {
            ClipMap (te::AudioClipBase& c, double fileSeconds)
                : clip (c), reversed (c.getIsReversed()), fileLen (fileSeconds), len (c.getPosition().getLength().inSeconds())
            {
                const int n = juce::jlimit (50, 4000, (int) (len / 0.01));

                for (int i = 0; i <= n; ++i)
                    points.push_back ({ len * i / n, toSource (len * i / n) });
            }

            double toSource (double t) const
            {
                const double s = clipSourceTime (clip, t);
                return reversed ? fileLen - s : s;
            }

            // First clip second that plays source second s, -1 = not audible
            double toClip (double s) const
            {
                for (size_t i = 1; i < points.size(); ++i)
                    if (goesOn (i))
                    {
                        const auto [t0, s0] = points[i - 1];
                        const auto [t1, s1] = points[i];

                        if (s >= juce::jmin (s0, s1) && s <= juce::jmax (s0, s1))
                            return std::abs (s1 - s0) > 1.0e-9 ? t0 + (t1 - t0) * (s - s0) / (s1 - s0) : t0;
                    }

                return -1.0;
            }

            // Does the file run on between two points (no loop restart)?
            bool goesOn (size_t i) const
            {
                const double d = points[i].second - points[i - 1].second;
                return reversed ? d <= 0.0 : d >= 0.0;
            }

            bool restartsBetween (double a, double b) const
            {
                for (size_t i = 1; i < points.size(); ++i)
                    if (points[i].first > a && points[i - 1].first < b && ! goesOn (i))
                        return true;

                return false;
            }

            te::AudioClipBase& clip;   // only toSource: the rest also runs in a job (findClicks)
            bool reversed;
            double fileLen, len;
            std::vector<std::pair<double, double>> points;
        };

        // Part of a file range that the clip plays, as clip seconds
        bool spanInClip (const ClipMap& map, double start, double end, double& a, double& b)
        {
            a = b = -1.0;

            for (size_t i = 0; i < map.points.size(); ++i)
                if (const auto [t, s] = map.points[i]; s >= start && s <= end && (a < 0.0 || map.goesOn (i)))
                {
                    if (a < 0.0) a = t;
                    b = t;
                }
                else if (a >= 0.0)
                    break;

            for (double s : { start, end })
                if (const double t = map.toClip (s); t >= 0.0)
                {
                    if (a < 0.0) a = b = t;
                    a = juce::jmin (a, t);
                    b = juce::jmax (b, t);
                }

            return a >= 0.0 && b > a;
        }

        juce::var regionVar (const juce::ValueTree& g, const ClipMap& map)
        {
            const double start = g.getProperty ("start", 0.0), end = g.getProperty ("end", 0.0);
            auto* o = new juce::DynamicObject();
            o->setProperty ("region", (int) g.getProperty ("id", 0));
            o->setProperty ("sourceStart", r3 (start));
            o->setProperty ("sourceEnd", r3 (end));

            if ((double) g.getProperty ("fLow", 0.0) > 0.0)  o->setProperty ("fLow", g.getProperty ("fLow"));
            if ((double) g.getProperty ("fHigh", 0.0) > 0.0) o->setProperty ("fHigh", g.getProperty ("fHigh"));

            if (double a, b; spanInClip (map, start, end, a, b))
            {
                o->setProperty ("start", r3 (a));
                o->setProperty ("end", r3 (b));
            }

            return juce::var (o);
        }

        juce::Array<juce::var> regionsVar (const juce::ValueTree& r, const ClipMap& map)
        {
            juce::Array<juce::var> out;

            for (auto g : r)
                if (g.hasType (regionId))
                    out.add (regionVar (g, map));

            return out;
        }

        void setClipFile (DawdContext& ctx, te::AudioClipBase& ac, const juce::File& f)
        {
            ac.getSourceFileReference().setToFile (f, te::SourceFileReference::PathStyle::chooseBest, true);
            ctx.engine->getAudioFileManager().validateFile (te::AudioFile (*ctx.engine, f), true);
        }

        juce::File repairFileFor (DawdContext& ctx, const juce::String& clipName)
        {
            auto editFile = ctx.edit->editFileRetriever ? ctx.edit->editFileRetriever() : juce::File();
            auto dir = editFile != juce::File() ? editFile.getSiblingFile ("media")
                                                : juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("dawd-media");
            dir.createDirectory();
            return dir.getNonexistentChildFile (juce::File::createLegalFileName (clipName) + "-repair", ".wav", false);
        }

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
                err = "not an audio clip: " + name + " - " + op + " works on audio";

            return ac;
        }

        // Field sensitivity 0..1, or the given default
        juce::String readSensitivity (const juce::var& cmd, double& out)
        {
            if (! cmd.hasProperty ("sensitivity"))
                return {};

            auto v = cmd.getProperty ("sensitivity", {});

            if (! isNumber (v) || (double) v < 0.0 || (double) v > 1.0)
                return "sensitivity must be a number 0..1 (higher finds quieter clicks, default 0.5)";

            out = v;
            return {};
        }
    }

    bool isRepaired (const te::AudioClipBase& ac) { return repairOf (ac).isValid(); }

    juce::var clipRepairOf (const te::AudioClipBase& ac)
    {
        auto r = repairOf (ac);

        if (! r.isValid())
            return {};

        auto* o = new juce::DynamicObject();
        o->setProperty ("clicks", (int) storedClicks (r).size());
        o->setProperty ("regions", r.getNumChildren());
        o->setProperty ("original", r.getProperty ("source"));
        o->setProperty ("file", r.getProperty ("file"));
        return juce::var (o);
    }

    // What the answer needs from the clip, read before the search (which may
    // run in a job)
    struct ClickClip
    {
        std::unique_ptr<ClipMap> map;       // only for a clip
        std::vector<Click> done;            // repaired ones
        juce::Array<juce::var> regions;
        juce::String name;
        int track = -1;
        bool repaired = false;
    };

    static juce::var clicksResult (const std::vector<Click>& found, const ClickClip& clip, const juce::File& file,
                                   double sensitivity, double sampleRate, double length)
    {
        juce::Array<juce::var> clicks;
        int inClip = 0;

        for (int i = 0; i < (int) found.size(); ++i)
        {
            const auto& c = found[(size_t) i];
            const double t = clip.map != nullptr ? clip.map->toClip ((c.start + c.end) * 0.5 / sampleRate) : 0.0;
            inClip += t >= 0.0 ? 1 : 0;

            if (clicks.size() >= maxListed)
                continue;

            auto* o = new juce::DynamicObject();
            o->setProperty ("click", i);

            if (clip.map != nullptr && t >= 0.0)
                o->setProperty ("time", r3 (t));

            o->setProperty ("sourceTime", r3 (c.start / sampleRate));
            o->setProperty ("ms", std::round ((c.end - c.start) * 10000.0 / sampleRate) / 10.0);
            o->setProperty ("strength", std::round (c.strength));

            for (auto& d : clip.done)
                if (d.start < c.end && c.start < d.end)
                    o->setProperty ("repaired", true);

            clicks.add (juce::var (o));
        }

        auto res = resultObj (true, { { "clicks", clicks }, { "count", (int) found.size() }, { "sensitivity", sensitivity },
                                      { "file", file.getFullPathName() }, { "length", r3 (length) } });

        if (clip.map != nullptr)
        {
            auto* o = res.getDynamicObject();
            o->setProperty ("track", clip.track);
            o->setProperty ("name", clip.name);
            o->setProperty ("inClip", inClip);
            o->setProperty ("repaired", clip.repaired);
            o->setProperty ("regions", clip.regions);
        }

        return res;
    }

    juce::var opFindClicks (DawdContext& ctx, const juce::var& cmd)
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

            ac = audioClipOf (ctx, cmd, "findClicks", err);

            if (ac == nullptr)
                return resultObj (false, { { "error", err } });

            file = repairSourceOf (*ac);
        }

        auto stored = ac != nullptr ? repairOf (*ac) : juce::ValueTree();
        double sensitivity = stored.isValid() ? (double) stored.getProperty ("sensitivity", 0.5) : 0.5;

        if (auto e = readSensitivity (cmd, sensitivity); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        std::shared_ptr<juce::AudioFormatReader> reader = openAudio (ctx, file, err);

        if (reader == nullptr)
            return resultObj (false, { { "error", err } });

        const double sampleRate = reader->sampleRate, length = (double) reader->lengthInSamples / sampleRate;
        auto clip = std::make_shared<ClickClip>();

        if (ac != nullptr)
        {
            clip->map = std::make_unique<ClipMap> (*ac, length);
            clip->done = storedClicks (stored);
            clip->regions = regionsVar (stored, *clip->map);
            clip->name = ac->getName();
            clip->track = (int) (double) cmd.getProperty ("track", -1.0);
            clip->repaired = stored.isValid();
        }

        std::vector<Click> known;
        const bool cached = clickCache().find (ClickCache::keyOf (file, sensitivity), known);

        if (cached)
            return clicksResult (known, *clip, file, sensitivity, sampleRate, length);

        auto work = [=]
        {
            const auto audio = progress::part (0.0, 0.05, [&] { return readAudio (*reader); });
            const auto found = progress::part (0.05, 1.0, [&] { return clicksOf (file, *audio, sensitivity); });
            return clicksResult (found, *clip, file, sensitivity, sampleRate, length);
        };

        return inBackground (cmd, length) ? startAnalysisJob (ctx, "findClicks", std::move (work)) : work();
    }

    juce::var opRepairClip (DawdContext& ctx, const juce::var& cmd)
    {
        auto fail = [] (const juce::String& e) { return resultObj (false, { { "error", e } }); };
        juce::String err;
        auto* ac = audioClipOf (ctx, cmd, "repairClip", err);

        if (ac == nullptr)
            return fail (err);

        const auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        const auto name = ac->getName();
        auto tracks = userTracks (*ctx.edit);
        auto* track = tracks[trackIndex];
        auto* group = laneGroupOf (*track) != nullptr ? laneGroupOf (*track) : track;

        if (auto e = frozenTrackError (ctx, tracks.indexOf (group)); e.isNotEmpty())
            return fail (e);

        if (auto e = araClipError (*ac); e.isNotEmpty())
            return fail (e);

        if (isClipProcessed (*ac))
            return fail ("clip is processed (processClip) - repair it before processClip, or processClip clear: true first");

        if (isPitchCorrected (*ac))
            return fail ("clip is pitch corrected (correctPitch) - repair it before correctPitch, or correctPitch clear: true first");

        const bool clear = (bool) cmd.getProperty ("clear", false);
        const bool hasClicks = cmd.hasProperty ("clicks"), hasRemove = cmd.hasProperty ("remove");
        const bool hasRegion = cmd.hasProperty ("start") || cmd.hasProperty ("end") || cmd.hasProperty ("fLow") || cmd.hasProperty ("fHigh");

        if (clear + hasClicks + hasRemove + hasRegion != 1)
            return fail ("need one of: clicks (true, a list from findClicks or false), start and end (seconds from the clip start, with fLow/fHigh in Hz for a band), remove: [region] or clear: true");

        const auto old = repairOf (*ac);
        const auto source = repairSourceOf (*ac);

        if (clear && ! old.isValid())
            return fail ("clip has no repairs to clear");

        auto audio = readAudio (ctx, source, err);

        if (audio == nullptr)
            return fail (err);

        // The new set of repairs
        auto next = old.isValid() ? old.createCopy() : juce::ValueTree (repairTreeId);
        const ClipMap map (*ac, audio->length());
        juce::var added;
        int count = -1;

        if (clear)
        {
            next.removeAllChildren (nullptr);
            next.removeProperty ("clicks", nullptr);
        }
        else if (hasClicks)
        {
            double sensitivity = next.getProperty ("sensitivity", 0.5);

            if (auto e = readSensitivity (cmd, sensitivity); e.isNotEmpty())
                return fail (e);

            auto v = cmd.getProperty ("clicks", {});
            std::vector<Click> chosen;

            if (auto* list = v.getArray())
            {
                const auto found = clicksOf (source, *audio, sensitivity);

                for (auto& i : *list)
                {
                    const int k = isNumber (i) ? (int) i : -1;

                    if (k < 0 || k >= (int) found.size() || ! juce::approximatelyEqual ((double) k, (double) i))
                        return fail ("no such click: " + i.toString() + " (" + juce::String ((int) found.size())
                                     + " clicks at this sensitivity, index from findClicks)");

                    chosen.push_back (found[(size_t) k]);
                }
            }
            else if (! v.isBool())
                return fail ("clicks must be true (all), a list of click indexes (findClicks) or false (none)");
            else if ((bool) v)
            {
                chosen = clicksOf (source, *audio, sensitivity);

                if (chosen.empty())
                    return fail ("no clicks found at sensitivity " + juce::String (sensitivity) + " - try a higher one (up to 1), or mark the spot with start and end");
            }

            juce::StringArray s;

            for (auto& c : chosen)
                s.add (juce::String (c.start) + ":" + juce::String (c.end));

            count = s.size();
            next.setProperty ("clicks", s.joinIntoString (" "), nullptr);
            next.setProperty ("sensitivity", sensitivity, nullptr);
        }
        else if (hasRemove)
        {
            auto* list = cmd.getProperty ("remove", {}).getArray();

            if (list == nullptr || list->isEmpty())
                return fail ("remove must be a list of region numbers (findClicks: regions)");

            for (auto& i : *list)
            {
                auto g = isNumber (i) ? next.getChildWithProperty ("id", (int) i) : juce::ValueTree();

                if (! g.isValid())
                    return fail ("no such region: " + i.toString());

                next.removeChild (g, nullptr);
            }
        }
        else
        {
            for (auto key : { "start", "end" })
                if (! isNumber (cmd.getProperty (key, {})))
                    return fail ("need start and end (seconds from the clip start)");

            for (auto key : { "fLow", "fHigh" })
                if (cmd.hasProperty (key) && (! isNumber (cmd.getProperty (key, {})) || (double) cmd.getProperty (key, {}) < 0.0))
                    return fail (juce::String (key) + " must be a frequency in Hz");

            const double a = juce::jmax (0.0, (double) cmd.getProperty ("start", 0.0));
            const double b = juce::jmin (map.len, (double) cmd.getProperty ("end", 0.0));
            const double low = cmd.getProperty ("fLow", 0.0), high = cmd.getProperty ("fHigh", 0.0);

            if (b - a < 0.0005)
                return fail ("end must lie after start, both within the clip (0.." + juce::String (r3 (map.len)) + " s)");

            if (high > 0.0 && high < low + 20.0)
                return fail ("fHigh must be at least 20 Hz above fLow");

            if (low >= audio->sampleRate * 0.5)
                return fail ("fLow is above the highest frequency of the file (" + juce::String (audio->sampleRate * 0.5) + " Hz)");

            if (map.restartsBetween (a, b))
                return fail ("the loop starts again between start and end - mark a part inside one pass");

            double from = map.toSource (a), to = map.toSource (b);

            if (from > to)
                std::swap (from, to);

            from = juce::jmax (0.0, from);
            to = juce::jmin (audio->length(), to);

            if (to - from < 0.0005)
                return fail ("no audio of the file between start and end");

            if (to - from > maxRegion)
                return fail ("region is " + juce::String (r3 (to - from)) + " s long - at most " + juce::String (maxRegion)
                             + " s, the surroundings do not carry further");

            // Nothing left around it
            if (from < 0.01 && to > audio->length() - 0.01)
                return fail ("the region is the whole file - nothing around it to rebuild it from");

            int id = 0;

            for (auto g : next)
                id = juce::jmax (id, (int) g.getProperty ("id", 0));

            juce::ValueTree g (regionId);
            g.setProperty ("id", id + 1, nullptr);
            g.setProperty ("start", from, nullptr);
            g.setProperty ("end", to, nullptr);
            g.setProperty ("fLow", low, nullptr);
            g.setProperty ("fHigh", high, nullptr);
            next.appendChild (g, nullptr);
            added = regionVar (g, map);
        }

        AliasEdit alias (*ac);
        const auto clicks = storedClicks (next);
        const bool any = ! clicks.empty() || next.getNumChildren() > 0;
        auto played = source;
        const auto started = juce::Time::getMillisecondCounterHiRes();

        if (any)
        {
            auto& s = audio->samples;

            for (auto& c : clicks)
                repair::repairClick (s, c.start, c.end);

            for (auto g : next)
                repair::repairRegion (s, audio->sampleRate, (int) std::llround ((double) g.getProperty ("start") * audio->sampleRate),
                                      (int) std::llround ((double) g.getProperty ("end") * audio->sampleRate),
                                      g.getProperty ("fLow"), g.getProperty ("fHigh"));

            played = repairFileFor (ctx, name);
            std::unique_ptr<juce::AudioFormatWriter> w (juce::WavAudioFormat().createWriterFor (
                new juce::FileOutputStream (played), audio->sampleRate, (unsigned int) s.getNumChannels(), 32, {}, 0));

            if (w == nullptr || ! w->writeFromAudioSampleBuffer (s, 0, s.getNumSamples()))
            {
                w.reset();
                played.deleteFile();
                return fail ("cannot write " + played.getFullPathName());
            }

            w.reset();
            recordOrigins (played, { source.getFullPathName() });   // licence block
        }

        const double renderSec = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;

        if (old.isValid())
            ac->state.removeChild (old, nullptr);

        if (any || old.isValid())
            setClipFile (ctx, *ac, played);

        if (any)
        {
            next.setProperty ("source", source.getFullPathName(), nullptr);
            next.setProperty ("file", played.getFullPathName(), nullptr);
            ac->state.appendChild (next, nullptr);
        }

        const auto linked = alias.apply();
        saveCurrentEdit (ctx);
        auto params = new juce::DynamicObject();
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", name);

        for (auto key : { "clicks", "sensitivity", "start", "end", "fLow", "fHigh", "remove", "clear" })
            if (cmd.hasProperty (key))
                params->setProperty (key, cmd.getProperty (key, {}));

        recordNodeAction (ctx, "process", "repairClip", juce::var (params));

        auto res = resultObj (true, { { "track", trackIndex }, { "name", name }, { "repaired", any }, { "clicks", (int) clicks.size() },
                                      { "regions", any ? next.getNumChildren() : 0 }, { "file", played.getFullPathName() },
                                      { "renderSec", r3 (renderSec) } });

        if (any)
            res.getDynamicObject()->setProperty ("original", source.getFullPathName());

        if (! added.isVoid())
            res.getDynamicObject()->setProperty ("region", added);

        if (count == 0)
            res.getDynamicObject()->setProperty ("note", "no clicks chosen - the click repairs are off");

        addLinked (res, linked);
        return res;
    }
}
