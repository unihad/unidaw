#include "AnalysisSource.h"
#include "../EngineHelpers.h"
#include "../OpRegistry.h"
#include "../PitchCorrection.h"
#include "../Routing.h"
#include "../Sidechain.h"
#include "../Transcription.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <optional>
#include <set>

// Take ratings (ARCHITECTURE.md, take ratings; docs/producer-agent-concept.md,
// part 6): after a recording with several lanes unidaw rates each take per
// bar — timing against the 16th grid, pitch against the nearest semitone
// (audio), clipping, gaps where the other takes play, and with three takes
// or more MIDI notes that no other take plays — and names the best lane per
// range and the ranges to redo. With `against` (a goal point that measures
// against a reference, or a reference with mark/source) each take is also
// compared with compareVoice/compareDrums. unidaw measures, the agent
// judges. The rating is a note about the project (<project>/take-ratings.json,
// one entry per track): no version, no node action, no song undo; it knows
// the clips of each lane, so a later change marks it stale.
namespace dawd
{
    namespace
    {
        const double rate = 16000.0;   // analysis rate (pitch tracker, onsets, level)
        const double silentDb = -50.0;
        const double gapDb = 20.0;     // this much under the loudest take = a gap
        const int redoBelow = 60;      // best score of a bar under this = redo

        juce::var err (const juce::String& e)
        {
            return resultObj (false, { { "error", e } });
        }

        juce::File ratingsFile (DawdContext& ctx)
        {
            return ctx.tree->projectDir.getChildFile ("take-ratings.json");
        }

        juce::Array<juce::var> readRatings (DawdContext& ctx)
        {
            juce::Array<juce::var> list;
            auto json = juce::JSON::parse (ratingsFile (ctx));

            if (auto* a = json.getProperty ("ratings", {}).getArray())
                for (auto& r : *a)
                    if (r.isObject() && r.getProperty ("track", {}).toString().isNotEmpty())
                        list.add (r);

            return list;
        }

        bool writeRatings (DawdContext& ctx, const juce::Array<juce::var>& list)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("format", "unidaw-take-ratings");
            o->setProperty ("version", 1);
            o->setProperty ("ratings", list);

            auto f = ratingsFile (ctx);
            juce::TemporaryFile tmp (f);

            return tmp.getFile().replaceWithText (juce::JSON::toString (juce::var (o)) + "\n")
                && tmp.overwriteTargetFileWithTemporary();
        }

        // The takes of a group: its lanes without the comp
        juce::Array<te::AudioTrack*> takesOf (te::Edit& edit, te::AudioTrack& group)
        {
            juce::Array<te::AudioTrack*> takes;

            for (auto* t : userTracks (edit))
                if (laneGroupOf (*t) == &group && ! isCompLane (*t))
                    takes.add (t);

            return takes;
        }

        // What a lane holds: clip id, start and length — a change of any
        // of them makes a stored rating stale
        juce::var fingerprint (te::AudioTrack& lane)
        {
            juce::StringArray f;

            for (auto* c : lane.getClips())
            {
                auto p = c->getPosition();
                f.add (c->itemID.toString() + "@" + juce::String (p.getStart().inSeconds(), 4)
                       + "+" + juce::String (p.getLength().inSeconds(), 4) + "/" + juce::String (p.getOffset().inSeconds(), 4));
            }

            return juce::var (f);
        }

        juce::var fingerprints (te::Edit& edit, te::AudioTrack& group)
        {
            auto* o = new juce::DynamicObject();

            for (auto* t : takesOf (edit, group))
                o->setProperty (t->getName(), fingerprint (*t));

            return juce::var (o);
        }

        bool isStale (te::Edit& edit, const juce::var& rating)
        {
            const auto name = rating.getProperty ("track", {}).toString();
            auto users = userTracks (edit);
            const int gi = trackIndexFor (edit, name);

            if (gi < 0 || laneGroupOf (*users[gi]) != nullptr)
                return true;

            auto now = fingerprints (edit, *users[gi]);
            auto then = rating.getProperty ("clips", {});
            auto* a = now.getDynamicObject();
            auto* b = then.getDynamicObject();

            if (a == nullptr || b == nullptr || a->getProperties().size() != b->getProperties().size())
                return true;

            for (auto& p : a->getProperties())
                if (juce::JSON::toString (p.value, true) != juce::JSON::toString (b->getProperty (p.name), true))
                    return true;

            return false;
        }

        struct Bar
        {
            int number = 1;
            double start = 0.0, end = 0.0, sixteenth = 0.125;
        };

        // Bars of the song (1-based from the song start, across the
        // sections with their tempo and time signature) that touch [from, to)
        std::vector<Bar> barsIn (te::Edit& edit, double from, double to)
        {
            std::vector<Bar> bars;
            auto secs = sortedSections (edit);
            auto tempos = sectionTempos (edit);
            int number = 1;

            for (size_t i = 0; i < secs.size(); ++i)
            {
                const double ss = secs[i]->getPosition().getStart().inSeconds();
                const double se = secs[i]->getPosition().getEnd().inSeconds();
                const double bpb = tempos[i].beatsPerBar();

                for (int k = 0;; ++k, ++number)
                {
                    const double a = ss + beatsToSeconds (edit, ss, k * bpb);

                    if (a >= se - 1e-6)
                        break;

                    const double b = juce::jmin (se, ss + beatsToSeconds (edit, ss, (k + 1) * bpb));

                    if (b > from + 1e-6 && a < to - 1e-6)
                        bars.push_back ({ number, a, b, (b - a) / (bpb * 4.0) });
                }
            }

            return bars;
        }

        // One take, analysed: mono at `rate` over the range (silence where it
        // has no clip), the pitch curve, onsets in song seconds; MIDI: notes
        struct Take
        {
            juce::String name;
            int index = -1;
            bool midi = false, playing = false;
            struct Part { juce::String name; te::EditItemID id; double start, end; juce::File wav; };
            std::vector<Part> parts;   // its clips in the range; wav: rendered
            std::vector<float> mono;
            pitchcorr::Curve curve;
            std::vector<double> onsets;
            struct Note { double start, end; int pitch; };
            std::vector<Note> notes;
            juce::File wav;   // the rendered take (for against)
        };

        // Onsets: rise of the level over 10 ms frames by 9 dB above the
        // quietest of the last 30 ms, at least -40 dBFS, 60 ms apart
        std::vector<double> onsetsOf (const std::vector<float>& mono, double from)
        {
            std::vector<double> out;
            const int hop = (int) (rate * 0.005), win = (int) (rate * 0.01);
            std::vector<double> db;

            for (int i = 0; i + win <= (int) mono.size(); i += hop)
            {
                double s = 0.0;

                for (int k = 0; k < win; ++k)
                    s += (double) mono[(size_t) (i + k)] * mono[(size_t) (i + k)];

                db.push_back (10.0 * std::log10 (s / win + 1e-12));
            }

            double last = -1.0;

            for (size_t i = 1; i < db.size(); ++i)
            {
                double low = db[i - 1];

                for (size_t k = i >= 6 ? i - 6 : 0; k < i; ++k)
                    low = juce::jmin (low, db[k]);

                const double t = (double) (i * (size_t) hop) / rate;

                if (db[i] > -40.0 && db[i] - low > 9.0 && (last < 0.0 || t - last > 0.06))
                {
                    // Exact start: the first sample in the frame window above a
                    // tenth of the frame's peak
                    const size_t a = i * (size_t) hop;
                    float pk = 0.0f;

                    for (size_t k = a; k < juce::jmin (mono.size(), a + (size_t) (2 * win)); ++k)
                        pk = juce::jmax (pk, std::abs (mono[k]));

                    size_t s = a >= (size_t) win ? a - (size_t) win : 0;

                    while (s < a + (size_t) win && s < mono.size() && std::abs (mono[s]) < 0.1f * pk)
                        ++s;

                    out.push_back (from + (double) s / rate);
                    last = t;
                }
            }

            return out;
        }

        // What a rating needs from the song: read once on the message thread,
        // everything after that works without the edit
        struct RatingJob
        {
            juce::String group;
            bool midi = false;
            double from = 0.0, to = 0.0;
            std::vector<Bar> bars;
            std::vector<Take> takes;
            juce::var clips;       // fingerprints
            int songVersion = 0;
        };

        void readTake (Take& take, te::AudioTrack& lane, double from, double to)
        {
            for (auto* c : lane.getClips())
            {
                const double cs = c->getPosition().getStart().inSeconds();
                const double ce = c->getPosition().getEnd().inSeconds();

                if (ce <= from || cs >= to)
                    continue;

                if (take.midi)
                    if (auto* mc = dynamic_cast<te::MidiClip*> (c))
                        for (auto* note : mc->getSequence().getNotes())
                        {
                            auto r = note->getEditTimeRange (*mc);

                            if (r.getStart().inSeconds() < ce - 1e-6 && r.getEnd().inSeconds() > cs)
                                take.notes.push_back ({ r.getStart().inSeconds(), juce::jmin (ce, r.getEnd().inSeconds()), note->getNoteNumber() });
                        }

                take.parts.push_back ({ c->getName(), c->itemID, cs, ce, {} });
            }

            if (take.midi)
                for (auto& nt : take.notes)
                    take.onsets.push_back (nt.start);
        }

        // Render the clips of a lane (also a muted one) in the open edit;
        // error text or ""
        juce::String renderTake (DawdContext& ctx, Take& take, const juce::File& dir)
        {
            for (size_t n = 0; n < take.parts.size(); ++n)
            {
                auto& part = take.parts[n];
                part.wav = dir.getChildFile ("t" + juce::String (take.index) + "-" + juce::String ((int) n) + ".wav");
                auto cmd = new juce::DynamicObject();
                cmd->setProperty ("file", part.wav.getFullPathName());
                cmd->setProperty ("track", take.index);
                cmd->setProperty ("name", part.name);
                cmd->setProperty ("bitDepth", 32);
                auto r = opRender (ctx, juce::var (cmd));

                if (! (bool) r.getProperty ("ok", false))
                    return take.name + ", clip " + part.name + ": " + r.getProperty ("error", {}).toString();
            }

            return {};
        }

        // Lay the rendered clips into the range; error text or ""
        juce::String layTake (te::Engine& engine, Take& take, double from, double to)
        {
            take.mono.assign ((size_t) std::ceil ((to - from) * rate) + 1, 0.0f);

            for (auto& part : take.parts)
            {
                std::unique_ptr<juce::AudioFormatReader> reader (
                    engine.getAudioFileFormatManager().readFormatManager.createReaderFor (part.wav));

                if (reader == nullptr)
                    return "cannot read the render of " + part.name;

                auto audio = transcription::loadResampled (*reader, 0, reader->lengthInSamples, rate, 1);

                if (audio.empty())
                    continue;

                const auto at = (juce::int64) std::llround ((part.start - from) * rate);

                for (size_t k = 0; k < audio[0].size(); ++k)
                {
                    const auto i = at + (juce::int64) k;

                    if (i >= 0 && i < (juce::int64) take.mono.size())
                        take.mono[(size_t) i] += audio[0][k];
                }
            }

            return {};
        }

        // Pitch and onsets of an audio take
        void analyseTake (Take& take, double from, const std::function<bool()>& stop = {})
        {
            take.curve = pitchcorr::track (take.mono, rate, stop);
            take.onsets = onsetsOf (take.mono, from);
        }

        // The take as one file for compareVoice/compareDrums (against)
        void writeTake (Take& take, const juce::File& dir)
        {
            take.wav = dir.getChildFile ("take-" + juce::String (take.index) + ".wav");
            juce::WavAudioFormat wavFormat;
            take.wav.deleteFile();

            if (auto os = std::unique_ptr<juce::FileOutputStream> (take.wav.createOutputStream()))
                if (auto w = std::unique_ptr<juce::AudioFormatWriter> (wavFormat.createWriterFor (os.get(), rate, 1, 32, {}, 0)))
                {
                    os.release();
                    const float* ch[] = { take.mono.data() };
                    w->writeFromFloatArrays (ch, 1, (int) take.mono.size());
                }
        }

        struct BarRating
        {
            bool rated = false;      // the take or another one plays here
            int score = 0;
            juce::StringArray issues;
            double timingMs = -1.0, timingMean = 0.0, cents = -1.0, levelDb = -120.0;
            bool clips = false;
        };

        double levelDb (const Take& t, const Bar& b, double from, float& peak, int& flat)
        {
            const auto a = (size_t) juce::jmax (0.0, (b.start - from) * rate);
            const auto e = (size_t) juce::jmin ((double) t.mono.size(), (b.end - from) * rate);
            double s = 0.0;
            peak = 0.0f;
            flat = 0;

            for (size_t i = a; i < e; ++i)
            {
                s += (double) t.mono[i] * t.mono[i];
                peak = juce::jmax (peak, std::abs (t.mono[i]));
                flat += std::abs (t.mono[i]) >= 0.99f ? 1 : 0;
            }

            return e > a ? 10.0 * std::log10 (s / (double) (e - a) + 1e-12) : -120.0;
        }

        // Rating of one take in one bar (others: all takes, for gaps and
        // notes no other take plays)
        BarRating rateBar (const Take& t, const std::vector<Take>& all, const Bar& b, double from, double to)
        {
            BarRating r;
            const double a = juce::jmax (b.start, from), e = juce::jmin (b.end, to);
            float peak = 0.0f;
            int flat = 0;
            r.levelDb = levelDb (t, b, from, peak, flat);
            int penalty = 0;

            // A note or onset belongs to the bar of its nearest 16th: a note
            // played a little early for the next bar counts there
            const double lo = a - b.sixteenth * 0.5, hi = e - b.sixteenth * 0.5;
            auto owns = [&] (double t) { return t >= lo && t < hi; };

            // Gap: silent (MIDI: no note) where the loudest take (most notes) plays
            auto notesIn = [&] (const Take& x)
            {
                int n = 0;

                for (auto& nt : x.notes)
                    n += owns (nt.start) ? 1 : 0;

                return n;
            };

            double loudest = -120.0;
            int most = 0;

            for (auto& o : all)
            {
                float p;
                int f;
                loudest = juce::jmax (loudest, levelDb (o, b, from, p, f));
                most = juce::jmax (most, notesIn (o));
            }

            if (t.midi ? most == 0 : loudest < silentDb)
                return r;   // nobody plays here: not rated

            r.rated = true;

            if (t.midi)
            {
                const int n = notesIn (t);

                if (n == 0)
                {
                    r.issues.add ("silent where another take plays");
                    return r;
                }

                if (n * 2 <= most)
                {
                    r.issues.add (juce::String (most - n) + " notes fewer than another take");
                    penalty += (int) std::lround (60.0 * (1.0 - (double) n / most));
                }

                // Notes no other take plays in this bar (three takes or more)
                if (all.size() >= 3)
                {
                    int odd = 0;

                    for (auto& nt : t.notes)
                    {
                        if (! owns (nt.start))
                            continue;

                        bool shared = false;

                        for (auto& o : all)
                            if (&o != &t)
                                for (auto& on : o.notes)
                                    shared = shared || (on.pitch == nt.pitch && owns (on.start));

                        odd += shared ? 0 : 1;
                    }

                    if (odd > 0)
                    {
                        r.issues.add (juce::String (odd) + (odd == 1 ? " note" : " notes") + " no other take plays");
                        penalty += juce::jmin (45, odd * 15);
                    }
                }
            }
            else
            {
                if (r.levelDb < silentDb || r.levelDb < loudest - gapDb)
                {
                    r.issues.add (r.levelDb < silentDb ? "silent where another take plays"
                                                       : juce::String (loudest - r.levelDb, 0) + " dB quieter than another take");
                    return r;
                }

                if (flat >= 3)
                {
                    r.clips = true;
                    r.issues.add ("clips");
                    penalty += 30;
                }

                // Pitch: median distance of the voiced frames to their semitone,
                // only where most of the sounding bar has a pitch
                std::vector<double> cents;
                int sounding = 0;

                for (double s = a; s < e; s += t.curve.hop)
                {
                    const auto i = (size_t) ((s - from) * rate);

                    if (i < t.mono.size() && std::abs (t.mono[i]) > 0.003f)
                        ++sounding;

                    const auto m = t.curve.at (s - from);

                    if (m > 0.0f)
                        cents.push_back (std::abs ((double) m - std::round ((double) m)) * 100.0);
                }

                if (cents.size() >= 10 && cents.size() * 10 >= (size_t) sounding * 3)
                {
                    std::nth_element (cents.begin(), cents.begin() + (long) cents.size() / 2, cents.end());
                    r.cents = cents[cents.size() / 2];

                    if (r.cents > 15.0)
                        r.issues.add ("pitch " + juce::String (juce::roundToInt (r.cents)) + " cents off");

                    penalty += (int) juce::jlimit (0.0, 50.0, (r.cents - 12.0) * 1.2);
                }
            }

            // Timing: onsets against the nearest 16th of the bar
            double sum = 0.0, signedSum = 0.0;
            int n = 0;

            for (auto o : t.onsets)
            {
                if (! owns (o))
                    continue;

                const double ph = (o - b.start) / b.sixteenth;
                const double dev = (ph - std::round (ph)) * b.sixteenth * 1000.0;
                sum += std::abs (dev);
                signedSum += dev;
                ++n;
            }

            if (n > 0)
            {
                r.timingMs = sum / n;
                r.timingMean = signedSum / n;

                if (r.timingMs > 15.0)
                    r.issues.add ("timing " + juce::String (juce::roundToInt (r.timingMs)) + " ms off the grid"
                                  + (std::abs (r.timingMean) > 0.6 * r.timingMs ? (r.timingMean > 0 ? " (late)" : " (early)") : juce::String()));

                penalty += (int) juce::jlimit (0.0, 50.0, (r.timingMs - 10.0) * 1.5);
            }

            r.score = juce::jlimit (0, 100, 100 - penalty);
            return r;
        }

        // Range of the command: section (+ start/end ignored), start/end, or
        // the clips of the takes. Error text or ""
        juce::String rangeOf (te::Edit& edit, const juce::var& cmd, const juce::Array<te::AudioTrack*>& takes,
                              double& from, double& to)
        {
            const bool secs = cmd.hasProperty ("start") || cmd.hasProperty ("end");

            if (secs && cmd.hasProperty ("section"))
                return "use section or start/end, not both";

            if (cmd.hasProperty ("section"))
            {
                auto name = cmd.getProperty ("section", {}).toString();
                auto* s = findSection (edit, name);

                if (s == nullptr)
                    return "no such section: " + name;

                from = s->getPosition().getStart().inSeconds();
                to = s->getPosition().getEnd().inSeconds();
                return {};
            }

            from = 1e9;
            to = 0.0;

            for (auto* t : takes)
                for (auto* c : t->getClips())
                {
                    from = juce::jmin (from, c->getPosition().getStart().inSeconds());
                    to = juce::jmax (to, c->getPosition().getEnd().inSeconds());
                }

            if (secs)
            {
                if (! (cmd.hasProperty ("start") && cmd.hasProperty ("end")))
                    return "need start and end (song seconds)";

                from = (double) cmd.getProperty ("start", 0.0);
                to = (double) cmd.getProperty ("end", 0.0);

                if (from < 0.0)
                    return "start must be >= 0";
            }

            if (to <= from + 0.05)
                return secs ? "end must lie after start" : "the takes have no clips to rate";

            if (to - from > 600.0)
                return juce::String::fromUTF8 ("range longer than 10 minutes — rate a section or start/end");

            return {};
        }

        // against: {point} (a goal point that measures against a reference)
        // or {reference, mark?, source?, drums?}. The reference side for
        // compareVoice/compareDrums, the op and a description; error text or ""
        juce::String resolveAgainst (DawdContext& ctx, const juce::var& against, juce::var& refSide, juce::String& op,
                                     juce::var& described)
        {
            if (! against.isObject())
                return "against needs {point} (a goal point that measures against a reference) or {reference, mark?, source?, drums?}";

            auto* d = new juce::DynamicObject();
            juce::var spec;
            bool drums = (bool) against.getProperty ("drums", false);

            if (against.hasProperty ("point"))
            {
                const auto id = against.getProperty ("point", {}).toString().trim();
                auto goal = juce::JSON::parse (ctx.tree->projectDir.getChildFile ("song-goal.json"));
                juce::var point;

                if (auto* pts = goal.getProperty ("points", {}).getArray())
                    for (auto& p : *pts)
                        if (p.getProperty ("id", {}).toString() == id)
                            point = p;

                if (! point.isObject())
                    return "no such goal point: " + id;

                auto m = point.getProperty ("measure", {});
                auto ag = m.getProperty ("against", {});

                if (! ag.hasProperty ("reference"))
                    return "goal point " + id + juce::String::fromUTF8 (" measures against no reference — rateTakes compares the takes with the reference of the point (Measure… in the Song goal panel)");

                spec = ag.clone();
                const auto mop = m.getProperty ("op", {}).toString();
                drums = drums || mop == "compareDrums" || mop == "describeDrums";
                d->setProperty ("point", id);
                d->setProperty ("text", point.getProperty ("text", {}));
            }
            else if (against.hasProperty ("reference") || against.hasProperty ("mark"))
                spec = against.clone();
            else
                return "against needs {point} (a goal point that measures against a reference) or {reference, mark?, source?, drums?}";

            auto* s = spec.getDynamicObject();
            s->removeProperty ("drums");
            s->removeProperty ("section");   // {section} of a measure: own song, not a reference

            for (auto key : { "reference", "mark", "source" })
                if (spec.hasProperty (key))
                    d->setProperty (key, spec.getProperty (key, {}));

            juce::String e;

            if (spec.hasProperty ("reference"))
                if (findReference (ctx, spec.getProperty ("reference", {}), e).isVoid())
                    return e;

            if (spec.hasProperty ("mark"))
            {
                juce::var mark;

                if (findReferenceMark (ctx, spec.getProperty ("mark", {}).toString(), mark, e).isVoid())
                    return e;
            }

            op = drums ? "compareDrums" : "compareVoice";
            d->setProperty ("op", op);
            refSide = spec;
            described = juce::var (d);
            return {};
        }

        juce::var laneRef (const Take& t)
        {
            return juce::var (t.name);
        }
    }

    namespace
    {
        // Check the command and read the takes; error text or ""
        juce::String prepareRating (DawdContext& ctx, const juce::var& cmd, RatingJob& job)
        {
            auto& edit = *ctx.edit;
            auto users = userTracks (edit);

            if (! cmd.hasProperty ("track"))
                return "need track (a track with takes, or one of its lanes)";

            const int ti = (int) (double) cmd.getProperty ("track", -1.0);

            if (ti < 0 || ti >= users.size())
                return "no such track: " + cmd.getProperty ("track", {}).toString();

            auto* group = laneGroupOf (*users[ti]) != nullptr ? laneGroupOf (*users[ti]) : users[ti];
            auto lanes = takesOf (edit, *group);

            if (lanes.size() < 2)
                return "track " + group->getName() + " has " + juce::String (lanes.size()) + (lanes.size() == 1 ? " take" : " takes")
                       + juce::String::fromUTF8 (" — rateTakes compares two takes or more (record again, or addClip with newLane)");

            if (auto e = rangeOf (edit, cmd, lanes, job.from, job.to); e.isNotEmpty())
                return e;

            job.group = group->getName();
            job.midi = isMidiTrack (*group);
            job.bars = barsIn (edit, job.from, job.to);
            job.clips = fingerprints (edit, *group);
            job.songVersion = ctx.stateVersion;

            for (auto* l : lanes)
            {
                Take t;
                t.name = l->getName();
                t.index = users.indexOf (l);
                t.midi = job.midi;
                t.playing = ! l->isMuted (false);
                readTake (t, *l, job.from, job.to);
                job.takes.push_back (std::move (t));
            }

            return {};
        }

        const auto noBars = juce::String::fromUTF8 ("no bars in the range — add a section first");

        juce::var finishRating (DawdContext& ctx, const RatingJob& job, const juce::String& compareOp,
                                const juce::var& refSide, const juce::var& againstInfo);
    }

    juce::var opRateTakes (DawdContext& ctx, const juce::var& cmd)
    {
        RatingJob job;

        if (auto e = prepareRating (ctx, cmd, job); e.isNotEmpty())
            return err (e);

        juce::var refSide, againstInfo;
        juce::String compareOp;

        if (cmd.hasProperty ("against"))
            if (auto e = resolveAgainst (ctx, cmd.getProperty ("against", {}), refSide, compareOp, againstInfo); e.isNotEmpty())
                return err (e);

        if (job.bars.empty())
            return err (noBars);

        // Render and analyse every take
        juce::TemporaryFile tmpDir;
        struct DirGuard { juce::File f; ~DirGuard() { f.deleteRecursively(); } } guard { tmpDir.getFile() };
        auto& dir = guard.f;
        dir.createDirectory();

        for (auto& t : job.takes)
        {
            // MIDI: the notes are enough unless against compares the sound
            if (t.midi && compareOp.isEmpty())
                continue;

            if (auto e = renderTake (ctx, t, dir); e.isNotEmpty())
                return err (e);

            if (auto e = layTake (*ctx.engine, t, job.from, job.to); e.isNotEmpty())
                return err (e);

            if (! t.midi)
                analyseTake (t, job.from);

            writeTake (t, dir);
        }

        return finishRating (ctx, job, compareOp, refSide, againstInfo);
    }

    namespace
    {
    // Rate the analysed takes, best take per range, places to redo; stores
    // the result in the project
    juce::var finishRating (DawdContext& ctx, const RatingJob& job, const juce::String& compareOp,
                            const juce::var& refSide, const juce::var& againstInfo)
    {
        const auto& takes = job.takes;
        const auto& bars = job.bars;
        const double from = job.from, to = job.to;

        // Per bar and take
        std::vector<std::vector<BarRating>> rated (takes.size());

        for (size_t k = 0; k < takes.size(); ++k)
            for (auto& b : bars)
                rated[k].push_back (rateBar (takes[k], takes, b, from, to));

        // Best take per bar: highest score; on a tie the best of the
        // bar before (fewer cuts), then the first take
        juce::Array<juce::var> barList;
        std::vector<int> best (bars.size(), -1);

        for (size_t i = 0; i < bars.size(); ++i)
        {
            if (! rated[0][i].rated)
                continue;

            int bi = 0;

            for (size_t k = 1; k < takes.size(); ++k)
                if (rated[k][i].score > rated[(size_t) bi][i].score
                    || (rated[k][i].score == rated[(size_t) bi][i].score && i > 0 && best[i - 1] == (int) k))
                    bi = (int) k;

            best[i] = bi;
            auto* o = new juce::DynamicObject();
            o->setProperty ("bar", bars[i].number);
            o->setProperty ("start", juce::jmax (from, bars[i].start));
            o->setProperty ("end", juce::jmin (to, bars[i].end));
            o->setProperty ("best", laneRef (takes[(size_t) bi]));
            juce::Array<juce::var> scores;
            auto* issues = new juce::DynamicObject();

            for (size_t k = 0; k < takes.size(); ++k)
            {
                scores.add (rated[k][i].score);

                if (! rated[k][i].issues.isEmpty())
                    issues->setProperty (takes[k].name, juce::var (rated[k][i].issues));
            }

            o->setProperty ("scores", scores);
            o->setProperty ("issues", juce::var (issues));
            barList.add (juce::var (o));
        }

        // Merged ranges: the comp proposal (best take per range) and the
        // places to redo (best score under redoBelow)
        juce::Array<juce::var> bestRanges, redo, compRanges;

        for (size_t i = 0; i < bars.size();)
        {
            if (best[i] < 0)
            {
                ++i;
                continue;
            }

            size_t j = i;

            while (j + 1 < bars.size() && best[j + 1] == best[i])
                ++j;

            auto* o = new juce::DynamicObject();
            auto& t = takes[(size_t) best[i]];
            o->setProperty ("track", laneRef (t));
            o->setProperty ("start", juce::jmax (from, bars[i].start));
            o->setProperty ("end", juce::jmin (to, bars[j].end));
            o->setProperty ("bars", juce::Array<juce::var> { bars[i].number, bars[j].number });
            bestRanges.add (juce::var (o));

            auto* c = new juce::DynamicObject();
            c->setProperty ("track", laneRef (t));
            c->setProperty ("start", juce::jmax (from, bars[i].start));
            c->setProperty ("end", juce::jmin (to, bars[j].end));
            compRanges.add (juce::var (c));
            i = j + 1;
        }

        for (size_t i = 0; i < bars.size();)
        {
            auto bad = [&] (size_t x) { return best[x] >= 0 && rated[(size_t) best[x]][x].score < redoBelow; };

            if (! bad (i))
            {
                ++i;
                continue;
            }

            size_t j = i;
            juce::StringArray why;

            for (size_t x = i;; ++x)
            {
                for (auto& s : rated[(size_t) best[x]][x].issues)
                    why.addIfNotAlreadyThere (s.upToFirstOccurrenceOf (" (", false, false).replace (juce::String::fromUTF8 ("—"), "-"));

                if (x + 1 >= bars.size() || ! bad (x + 1))
                {
                    j = x;
                    break;
                }
            }

            // The kinds of problem, without the numbers of one bar
            juce::StringArray kinds;

            for (auto& w : why)
            {
                juce::String k = w.containsIgnoreCase ("timing") ? "timing"
                               : w.containsIgnoreCase ("pitch") ? "pitch"
                               : w.containsIgnoreCase ("clips") ? "clipping"
                               : w.containsIgnoreCase ("no other take") ? "wrong notes"
                               : "gaps";
                kinds.addIfNotAlreadyThere (k);
            }

            auto* o = new juce::DynamicObject();
            o->setProperty ("start", juce::jmax (from, bars[i].start));
            o->setProperty ("end", juce::jmin (to, bars[j].end));
            o->setProperty ("bars", juce::Array<juce::var> { bars[i].number, bars[j].number });
            o->setProperty ("why", "no take is good here: " + kinds.joinIntoString (", "));
            redo.add (juce::var (o));
            i = j + 1;
        }

        // Per take: mean of its rated bars, counts of the problems, the
        // bars where it is best; with against the distance to the goal
        juce::Array<juce::var> laneList;
        juce::StringArray goalErrors;

        for (size_t k = 0; k < takes.size(); ++k)
        {
            double sum = 0.0;
            int n = 0, bestBars = 0;
            int timing = 0, pitch = 0, clipping = 0, gaps = 0, wrong = 0;

            for (size_t i = 0; i < bars.size(); ++i)
            {
                auto& r = rated[k][i];

                if (! r.rated)
                    continue;

                sum += r.score;
                ++n;
                bestBars += best[i] == (int) k ? 1 : 0;

                for (auto& s : r.issues)
                {
                    timing += s.startsWith ("timing") ? 1 : 0;
                    pitch += s.startsWith ("pitch") ? 1 : 0;
                    clipping += s == "clips" ? 1 : 0;
                    wrong += s.contains ("no other take") ? 1 : 0;
                    gaps += (s.startsWith ("silent") || s.contains ("quieter") || s.contains ("fewer")) ? 1 : 0;
                }
            }

            auto* o = new juce::DynamicObject();
            auto& t = takes[k];
            o->setProperty ("track", t.index);
            o->setProperty ("name", t.name);
            o->setProperty ("playing", t.playing);
            const int quality = n > 0 ? juce::roundToInt (sum / n) : 0;
            o->setProperty ("quality", quality);
            o->setProperty ("bestBars", bestBars);
            auto* is = new juce::DynamicObject();
            is->setProperty ("timing", timing);
            is->setProperty ("pitch", pitch);
            is->setProperty ("clipping", clipping);
            is->setProperty ("gaps", gaps);
            is->setProperty ("wrongNotes", wrong);
            o->setProperty ("issues", juce::var (is));
            int score = quality;

            if (compareOp.isNotEmpty())
            {
                auto c = juce::var (new juce::DynamicObject());
                c.getDynamicObject()->setProperty ("file", t.wav.getFullPathName());
                c.getDynamicObject()->setProperty ("reference", refSide.clone());

                if (compareOp == "compareVoice")
                    c.getDynamicObject()->setProperty ("timbre", false);

                juce::var res;
                auto e = resolveReferenceShorthand (ctx, compareOp, c);

                if (e.isEmpty())
                {
                    res = compareOp == "compareDrums" ? opCompareDrums (ctx, c) : opCompareVoice (ctx, c);

                    if (! (bool) res.getProperty ("ok", false))
                        e = res.getProperty ("error", {}).toString();
                }

                auto* g = new juce::DynamicObject();

                if (e.isNotEmpty())
                {
                    g->setProperty ("error", e);
                    goalErrors.addIfNotAlreadyThere (e);
                }
                else
                {
                    juce::Array<juce::var> devs;
                    int count = 0;

                    if (auto* dl = res.getProperty ("deviations", {}).getArray())
                        for (auto& dv : *dl)
                        {
                            ++count;

                            if (devs.size() < 3)
                            {
                                auto* x = new juce::DynamicObject();
                                x->setProperty ("what", dv.getProperty ("what", {}));

                                if (dv.hasProperty ("ref"))
                                {
                                    x->setProperty ("ref", dv.getProperty ("ref", {}));
                                    x->setProperty ("yours", dv.getProperty ("yours", {}));
                                }

                                devs.add (juce::var (x));
                            }
                        }

                    const int gs = juce::jmax (0, 100 - 15 * count);
                    g->setProperty ("score", gs);
                    g->setProperty ("deviations", count);
                    g->setProperty ("top", devs);
                    score = juce::roundToInt (0.6 * quality + 0.4 * gs);
                }

                o->setProperty ("goal", juce::var (g));
            }

            o->setProperty ("score", score);
            laneList.add (juce::var (o));
        }

        // Best take overall
        int top = 0;

        for (int k = 1; k < laneList.size(); ++k)
            if ((int) laneList[k].getProperty ("score", 0) > (int) laneList[top].getProperty ("score", 0))
                top = k;

        auto res = resultObj (true);
        auto* o = res.getDynamicObject();
        o->setProperty ("track", job.group);
        o->setProperty ("start", from);
        o->setProperty ("end", to);

        if (! againstInfo.isVoid())
            o->setProperty ("against", againstInfo);

        o->setProperty ("lanes", laneList);
        o->setProperty ("bestLane", laneList[top].getProperty ("name", {}));
        o->setProperty ("best", bestRanges);
        o->setProperty ("redo", redo);
        o->setProperty ("bars", barList);

        auto* comp = new juce::DynamicObject();
        comp->setProperty ("op", "compLane");
        comp->setProperty ("ranges", compRanges);
        o->setProperty ("comp", juce::var (comp));
        o->setProperty ("at", juce::Time::getCurrentTime().toISO8601 (true));
        o->setProperty ("songVersion", job.songVersion);

        if (! goalErrors.isEmpty())
            o->setProperty ("note", "against: " + goalErrors.joinIntoString ("; "));

        // Into the project: replaces the rating of this track
        auto stored = res.clone();
        stored.getDynamicObject()->removeProperty ("ok");
        stored.getDynamicObject()->setProperty ("clips", job.clips);
        auto list = readRatings (ctx);

        for (int i = list.size(); --i >= 0;)
            if (list[i].getProperty ("track", {}).toString() == job.group)
                list.remove (i);

        list.add (stored);

        if (! writeRatings (ctx, list))
            return err ("cannot write " + ratingsFile (ctx).getFullPathName());

        o->setProperty ("stale", false);
        return res;
    }
    }

    juce::var takeRatingState (DawdContext& ctx)
    {
        if (! ctx.tree || ctx.edit == nullptr || ! ratingsFile (ctx).existsAsFile())
            return {};

        auto* o = new juce::DynamicObject();

        for (auto& r : readRatings (ctx))
        {
            auto* x = new juce::DynamicObject();
            x->setProperty ("stale", isStale (*ctx.edit, r));
            o->setProperty (r.getProperty ("track", {}).toString(), juce::var (x));
        }

        return juce::var (o);
    }

    juce::var opTakeRatings (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto list = readRatings (ctx);
        juce::String only;

        if (cmd.hasProperty ("track"))
        {
            auto users = userTracks (edit);
            const int ti = (int) (double) cmd.getProperty ("track", -1.0);

            if (ti < 0 || ti >= users.size())
                return err ("no such track: " + cmd.getProperty ("track", {}).toString());

            auto* group = laneGroupOf (*users[ti]) != nullptr ? laneGroupOf (*users[ti]) : users[ti];
            only = group->getName();
        }

        juce::Array<juce::var> out;

        for (auto& r : list)
        {
            if (only.isNotEmpty() && r.getProperty ("track", {}).toString() != only)
                continue;

            auto c = r.clone();
            c.getDynamicObject()->removeProperty ("clips");
            c.getDynamicObject()->setProperty ("stale", isStale (edit, r));
            out.add (c);
        }

        return resultObj (true, { { "ratings", out } });
    }
}

namespace dawd
{
    namespace
    {
        juce::String barsText (const juce::var& bars)
        {
            const int a = (int) bars[0], b = (int) bars[1];
            return a == b ? "bar " + juce::String (a) : "bars " + juce::String (a) + juce::String::fromUTF8 ("–") + juce::String (b);
        }

        // One line for the chat: the new take, the best take, best per
        // range, the places to redo
        juce::String takeHintText (const juce::var& r, const juce::String& take)
        {
            auto scoreOf = [&] (const juce::String& name)
            {
                if (auto* lanes = r.getProperty ("lanes", {}).getArray())
                    for (auto& l : *lanes)
                        if (l.getProperty ("name", {}).toString() == name)
                            return (int) l.getProperty ("score", 0);
                return -1;
            };

            const auto best = r.getProperty ("bestLane", {}).toString();
            juce::String t = "New take " + take + " on " + r.getProperty ("track", {}).toString() + ": score " + juce::String (scoreOf (take));
            t << (best == take ? ", the best take." : ". Best take: " + best + " (" + juce::String (scoreOf (best)) + ").");
            juce::StringArray ranges;

            if (auto* list = r.getProperty ("best", {}).getArray())
                for (auto& b : *list)
                    ranges.add (barsText (b.getProperty ("bars", {})) + " " + b.getProperty ("track", {}).toString());

            if (! ranges.isEmpty())
                t << " Best per range: " << ranges.joinIntoString (", ") << ".";

            juce::StringArray redo;

            if (auto* list = r.getProperty ("redo", {}).getArray())
                for (auto& x : *list)
                    redo.add (barsText (x.getProperty ("bars", {})) + " ("
                              + x.getProperty ("why", {}).toString().replace ("no take is good here: ", "") + ")");

            t << (redo.isEmpty() ? juce::String (" Nothing to redo.") : " Redo: " + redo.joinIntoString (", ") + ".");
            return t;
        }
    }

    namespace
    {
        // The recorded track in an edit of its own for rendering: its lanes and
        // the modules, groups and tracks their signal runs through. The rest of
        // the song is silent in such a render and stays out — with it every
        // check would load all plugins of the song. The master chain is
        // bypassed like in render {track, name}. nullptr if it does not load.
        std::unique_ptr<te::Edit> copyForTakes (DawdContext& ctx, te::AudioTrack& group)
        {
            auto& edit = *ctx.edit;
            const auto users = userTracks (edit);
            const auto feedback = routingFeedbackEdges (edit);
            const auto lanes = takesOf (edit, group);
            std::set<te::AudioTrack*> keep { &group };

            for (auto* l : lanes)
                keep.insert (l);

            juce::StringArray ids { trackNodeId (edit, group) };

            for (int i = 0; i < ids.size(); ++i)
            {
                const auto id = ids[i];
                auto node = findRouteNode (edit, id);

                if (node.track == nullptr)
                    continue;   // main

                keep.insert (node.track);
                auto next = targetsOf (edit, node);
                next.addArray (sidechainTargetsOf (edit, id));

                for (auto& [from, to] : feedback)
                    if (from == id)
                        next.add (to);

                for (auto& n : next)
                    ids.addIfNotAlreadyThere (n);
            }

            std::set<juce::String> droppedTracks, droppedRacks, keptRacks, masterRacks;
            const auto masters = masterModules (edit);

            // What may stay out; the sum and the track of the parked outputs
            // always belong to it
            std::set<te::AudioTrack*> optional;

            for (auto* t : users)
            {
                optional.insert (t);
                optional.insert (freezeTrackOf (edit, *t));   // or nullptr
            }

            for (auto& id : moduleIds (edit))
                optional.insert (findModuleTrack (edit, id));

            for (auto& id : groupIds (edit))
                optional.insert (findGroupTrack (edit, id));

            // The engine stores "goes into track" as the number of that track:
            // it changes when tracks before it stay out
            std::map<juce::String, juce::String> outputs;   // track -> its target track
            std::map<juce::String, int> numbers;

            for (auto* t : te::getAudioTracks (edit))
            {
                const bool kept = keep.count (t) > 0 || optional.count (t) == 0;
                auto* rack = moduleRackOf (*t);

                if (rack != nullptr && rack->type != nullptr)
                    (kept ? keptRacks : droppedRacks).insert (rack->rackTypeID.toString());

                if (! kept)
                {
                    droppedTracks.insert (t->itemID.toString());
                    continue;
                }

                const auto number = (int) numbers.size() + 1;
                numbers[t->itemID.toString()] = number;

                if (auto* target = t->getOutput().getDestinationTrack())
                    outputs[t->itemID.toString()] = target->itemID.toString();
            }

            for (auto& id : masters)
                if (auto* t = findModuleTrack (edit, id))
                    if (auto* rack = moduleRackOf (*t); rack != nullptr && rack->type != nullptr)
                        masterRacks.insert (rack->rackTypeID.toString());

            auto needed = [&] (const juce::String& rackId) { return keptRacks.count (rackId) > 0 && masterRacks.count (rackId) == 0; };

            // Current values into the state; asking an external plugin for its
            // state takes time, so only those the copy loads
            for (auto* p : te::getAllPlugins (edit, true))
                if (auto rack = p->getOwnerRackType(); rack == nullptr || dynamic_cast<te::ExternalPlugin*> (p) == nullptr || needed (rack->state[te::IDs::id].toString()))
                    p->flushPluginStateToValueTree();

            for (auto m : te::getAllModifiers (edit))
                m->flushPluginStateToValueTree();

            for (auto* l : lanes)
                l->flushStateToValueTree();

            juce::ValueTree state (edit.state.getType());
            state.copyPropertiesFrom (edit.state, nullptr);

            for (auto child : edit.state)
            {
                if (droppedTracks.count (child[te::IDs::id].toString()) > 0 && te::TrackList::isTrack (child))
                    continue;

                if (! child.hasType (te::IDs::RACKS))
                {
                    auto copy = child.createCopy();

                    if (auto it = outputs.find (child[te::IDs::id].toString()); it != outputs.end() && te::TrackList::isTrack (child))
                        copy.getChildWithName (te::IDs::OUTPUTDEVICES).getChildWithName (te::IDs::DEVICE)
                            .setProperty (te::IDs::name, "track " + juce::String (numbers[it->second]), nullptr);

                    state.appendChild (copy, nullptr);
                    continue;
                }

                juce::ValueTree racks (te::IDs::RACKS);
                racks.copyPropertiesFrom (child, nullptr);

                for (auto rack : child)
                {
                    const auto id = rack[te::IDs::id].toString();

                    if (droppedRacks.count (id) > 0 && keptRacks.count (id) == 0)
                        continue;

                    auto copy = rack.createCopy();

                    // Bypassed: do not load its external plugin either
                    if (masterRacks.count (id) > 0)
                        for (int i = copy.getNumChildren(); --i >= 0;)
                            if (copy.getChild (i).getChildWithName (te::IDs::PLUGIN)[te::IDs::type].toString() == te::ExternalPlugin::xmlTypeName)
                                copy.removeChild (i, nullptr);

                    racks.appendChild (copy, nullptr);
                }

                state.appendChild (racks, nullptr);
            }

            applySavedListening (state, listeningMutes (ctx, edit));
            const auto id = te::ProjectItemID::createNewID (te::ProjectID {});
            state.setProperty (te::IDs::projectID, id.toString(), nullptr);

            auto copy = te::Edit::createEdit (te::Edit::Options { *ctx.engine, state, id, te::Edit::forRendering, nullptr, 1,
                                                                  edit.editFileRetriever, edit.filePathResolver });

            if (copy == nullptr)
                return {};

            for (auto* l : lanes)
                if (auto* t = dynamic_cast<te::AudioTrack*> (te::findTrackForID (*copy, l->itemID)))
                    t->setMute (false);

            for (auto& m : masterModules (*copy))
                if (auto* t = findModuleTrack (*copy, m))
                    if (auto* rack = moduleRackOf (*t))
                        rack->state.setProperty (te::IDs::enabled, false, nullptr);

            refreshAutoCrossfades (*copy);   // the engine keeps fade lengths only in memory
            return copy;
        }
    }

    // Rates the takes of the recorded tracks one after the other. The song is
    // read in one go per track (RatingJob, copyForTakes), then the message
    // thread is free: the clips render and the analysis runs on the worker,
    // each step in between is a message of its own. The open edit is never
    // touched, so commands, playback and undo go on meanwhile. Nothing new
    // starts while recording.
    struct TakeCheck : std::enable_shared_from_this<TakeCheck>
    {
        explicit TakeCheck (DawdContext& c) : ctx (c) {}

        ~TakeCheck()
        {
            worker.stopThread (-1);   // ends at the next block or pitch frame
            clear();
        }

        void add (const juce::File& dir, const juce::String& track, const juce::String& take)
        {
            for (auto& e : queue)
                if (e.dir == dir && e.track == track)
                {
                    e.take = take;   // recorded again before its turn: the newer take
                    return;
                }

            queue.push_back ({ dir, track, take });

            if (! active)
            {
                active = true;
                then (&TakeCheck::nextTrack);
            }
        }

    private:
        using Step = void (TakeCheck::*)();
        struct Entry { juce::File dir; juce::String track, take; };

        struct Worker : juce::Thread
        {
            Worker() : juce::Thread ("take check") {}
            void run() override  { work(); }
            std::function<void()> work;
        };

        DawdContext& ctx;
        std::deque<Entry> queue;
        bool active = false;

        // The track in work
        Entry entry;
        std::unique_ptr<RatingJob> job;
        std::vector<Take::Part*> parts;   // the clips of all takes
        size_t part = 0;
        juce::File tmp;
        std::unique_ptr<te::Edit> copy;
        std::unique_ptr<DetachedRender> render;
        juce::uint32 waitingSince = 0;
        juce::String analysisError;
        Worker worker;   // goes before what it works on

        void clear()
        {
            render = nullptr;
            copy = nullptr;
            parts.clear();
            job = nullptr;

            if (tmp != juce::File())
                tmp.deleteRecursively();

            tmp = juce::File();
        }

        // Next step as a message. Not inside a command that waits in a nested
        // message loop or runs for a parked project, and not while recording
        void then (Step step, int delayMs = 0)
        {
            auto go = [weak = weak_from_this(), step]
            {
                if (auto self = weak.lock())
                {
                    if (self->ctx.songOpDepth > 0 || self->ctx.addressDepth > 0 || isRecording (self->ctx))
                        self->then (step, 50);
                    else
                        (self.get()->*step)();
                }
            };

            if (delayMs > 0)
                juce::Timer::callAfterDelay (delayMs, go);
            else
                juce::MessageManager::callAsync (go);
        }

        void inBackground (std::function<void()> work, Step step)
        {
            worker.waitForThreadToExit (-1);   // it has posted this step as its last act
            worker.work = [this, work = std::move (work), step]
            {
                work();

                if (! worker.threadShouldExit())
                    then (step);
            };
            worker.startThread();
        }

        bool projectOpen (const Entry& e) const
        {
            return ctx.tree && ctx.edit != nullptr && ctx.tree->projectDir == e.dir;
        }

        void nextTrack()
        {
            clear();

            while (! queue.empty())
            {
                entry = queue.front();
                queue.pop_front();

                if (begin())
                    return;
            }

            active = false;
        }

        // Reads the takes of `entry`; false: nothing to rate
        bool begin()
        {
            // The project changed, or undo or a deletion took the take
            if (! projectOpen (entry))
                return false;

            auto& edit = *ctx.edit;
            const auto users = userTracks (edit);
            const int track = trackIndexFor (edit, entry.track), take = trackIndexFor (edit, entry.take);

            if (track < 0 || track >= users.size() || take < 0 || take >= users.size() || laneGroupOf (*users[take]) != users[track])
                return false;

            auto* cmd = new juce::DynamicObject();
            cmd->setProperty ("track", track);
            const juce::var cmdVar (cmd);
            job = std::make_unique<RatingJob>();

            if (auto e = prepareRating (ctx, cmdVar, *job); e.isNotEmpty())
                return fail (e);

            if (job->bars.empty())
                return fail (noBars);

            if (job->midi)
            {
                then (&TakeCheck::finishTrack);
                return true;
            }

            if (auto e = frozenTrackError (ctx, track); e.isNotEmpty())
                return fail (e);

            tmp = juce::File::createTempFile ("takes");
            copy = tmp.createDirectory().wasOk() ? copyForTakes (ctx, *users[track]) : nullptr;

            if (copy == nullptr)
                return fail ("cannot copy the track for the render");

            for (auto& t : job->takes)
                for (auto& p : t.parts)
                {
                    p.wav = tmp.getChildFile ("clip-" + juce::String ((int) parts.size()) + ".wav");
                    parts.push_back (&p);
                }

            part = 0;
            waitingSince = juce::Time::getMillisecondCounter();
            then (&TakeCheck::startClip);
            return true;
        }

        void startClip()
        {
            if (part >= parts.size())
            {
                render = nullptr;
                copy = nullptr;
                inBackground ([this] { analyse(); }, &TakeCheck::finishTrack);
                return;
            }

            auto* clip = te::findClipForID (*copy, parts[part]->id);

            if (clip == nullptr)
                return failAndGoOn (partName() + ": not in the copy of the track");

            // A reversed clip plays a file the engine is still writing
            if (auto* ac = dynamic_cast<te::AudioClipBase*> (clip); ac != nullptr && ac->getIsReversed() && ac->isGeneratingPlaybackFile()
                                                                   && juce::Time::getMillisecondCounter() - waitingSince < 30000)
                return then (&TakeCheck::startClip, 50);

            if (render == nullptr)
            {
                te::Renderer::Parameters r (*copy);
                r.edit = copy.get();
                r.destFile = parts[part]->wav;
                r.audioFormat = ctx.engine->getAudioFileFormatManager().getWavFormat();
                r.bitDepth = 32;
                r.sampleRateForAudio = 44100.0;
                r.blockSizeForAudio = 512;
                r.canRenderInMono = false;
                r.checkNodesForAudio = false;
                r.ditheringEnabled = false;
                r.tracksToDo.setRange (0, (int) te::getAllTracks (*copy).size(), true);
                r.allowedClips.add (clip);
                r.time = clip->getEditTimeRange();
                render = std::make_unique<DetachedRender> (ctx, r);
            }

            if (auto e = render->start(); e.isNotEmpty())
                return failAndGoOn (partName() + ": " + e);

            inBackground ([this] { render->run(); }, &TakeCheck::endClip);
        }

        void endClip()
        {
            juce::String e;

            if (! render->finish (e))
                return then (&TakeCheck::startClip);   // read too late: the same clip again

            if (e.isNotEmpty())
                return failAndGoOn (partName() + ": " + e);

            render = nullptr;
            ++part;
            waitingSince = juce::Time::getMillisecondCounter();
            then (&TakeCheck::startClip);
        }

        void analyse()   // worker
        {
            analysisError = {};

            for (auto& t : job->takes)
            {
                if (analysisError = layTake (*ctx.engine, t, job->from, job->to); analysisError.isNotEmpty())
                    return;

                analyseTake (t, job->from, [this] { return worker.threadShouldExit(); });
            }
        }

        void finishTrack()
        {
            if (projectOpen (entry))
            {
                if (analysisError.isNotEmpty())
                    deliver (err (analysisError));
                else
                {
                    auto r = finishRating (ctx, *job, {}, {}, {});
                    auto* cmd = new juce::DynamicObject();
                    cmd->setProperty ("track", job->group);
                    appendEvent (ctx, "rateTakes", juce::var (cmd), r);
                    deliver (r);
                }
            }

            analysisError = {};
            then (&TakeCheck::nextTrack);
        }

        juce::String partName() const
        {
            for (auto& t : job->takes)
                for (auto& p : t.parts)
                    if (&p == parts[part])
                        return t.name + ", clip " + p.name;

            return {};
        }

        bool fail (const juce::String& e)
        {
            deliver (err (e));
            clear();
            return false;
        }

        void failAndGoOn (const juce::String& e)
        {
            if (projectOpen (entry))
                deliver (err (e));

            then (&TakeCheck::nextTrack);
        }

        void deliver (const juce::var& r)
        {
            const bool ok = r.getProperty ("ok", false);
            auto* ev = new juce::DynamicObject();
            ev->setProperty ("kind", "takeFinished");
            ev->setProperty ("track", entry.track);
            ev->setProperty ("take", entry.take);
            ev->setProperty ("ok", ok);
            ev->setProperty ("text", ok ? takeHintText (r, entry.take)
                                        : "Cannot rate the takes of " + entry.track + ": " + r.getProperty ("error", {}).toString());
            deliverHint (ctx, ev, "Comp the best takes of " + entry.track + " and tell me what to play differently in the next take.");
        }
    };

    // Trigger "take finished" (docs/producer-agent-concept.md, sections 5
    // and 6): after the reply of record stop — never while recording —
    // unidaw rates the takes of each recorded track with two takes or more
    // in the background (TakeCheck) and puts the result into the chat as a hint. No model: the agent only
    // hears of it when the user asks it ("Ask the producer").
    void scheduleTakeCheck (DawdContext& ctx, juce::var& recordResult)
    {
        if (! recordResult.getProperty ("ok", false) || ! ctx.tree || ctx.edit == nullptr || ! goalHintsOn (ctx))
            return;

        auto users = userTracks (*ctx.edit);
        std::vector<std::pair<juce::String, juce::String>> checks;   // track, new take
        juce::Array<juce::var> names;

        if (auto* takes = recordResult.getProperty ("takes", {}).getArray())
            for (auto& t : *takes)
            {
                const int lane = (int) t.getProperty ("track", -1), of = (int) t.getProperty ("laneOf", -1);

                if (lane < 0 || lane >= users.size() || of < 0 || of >= users.size()
                    || takesOf (*ctx.edit, *users[of]).size() < 2 || names.contains (users[of]->getName()))
                    continue;

                checks.push_back ({ users[of]->getName(), users[lane]->getName() });
                names.add (users[of]->getName());
            }

        if (checks.empty())
            return;

        recordResult.getDynamicObject()->setProperty ("takeCheck", names);
        const auto dir = ctx.tree->projectDir;

        if (ctx.takeCheck == nullptr)
            ctx.takeCheck = std::make_shared<TakeCheck> (ctx);

        for (auto& [track, take] : checks)
            ctx.takeCheck->add (dir, track, take);
    }
}
