#include "AnalysisSource.h"
#include "../AgentCli.h"
#include "../EngineHelpers.h"
#include "../OpRegistry.h"

#include <set>

// Song goal of a project (ARCHITECTURE.md, song goal; docs/producer-agent-
// concept.md, part 4): what the song should become — a summary and points,
// each with an optional measure (which op compares what against what,
// metrics and tolerance) that a later part checks. It lives in
// <project>/song-goal.json, format "unidaw-song-goal", version 1. Like the
// references it is a note about the project, not the song: no version, no
// node action, no song undo (the UI offers Undo after a delete).
// measureGoal runs the measures (a job, one point per step on the message
// thread like matchSound); saveAssessment keeps the agent's judgement with
// the measured metrics in assessments (the last 20).
// Hints (docs/producer-agent-concept.md, section 6): after a trigger unidaw
// measures the goal points itself and puts a hint into the chat when a
// status changes; "hints" (default on) and "speakUp" (default off: the hint
// also goes to the agent as a message) are settings of the file.
namespace dawd
{
    namespace
    {
        const int maxSummary = 1000;
        const int maxText = 300;
        const int maxPoints = 50;
        const int maxMetrics = 12;
        const int maxName = 60;
        const int maxAssessments = 20;
        const int maxNext = 10;
        const int maxNote = 500;

        // Ops a measure may name: the compare and describe ops
        const char* measureOps[] = { "analyze", "compareReference", "compareVoice", "compareDrums",
                                     "describeVoice", "describeTimbre", "describeDrums" };
        // The metrics a point can be measured with, per op (goalMetrics, the
        // list of the measure form): path into the reply, what it is, unit and
        // a tolerance to start with. Any other number of the reply works too
        struct GoalMetric { const char* name; const char* label; const char* unit; double tolerance; };

        #define DAWD_GOAL_LEVELS \
            { "lufs", "Loudness", "LUFS", 1 }, \
            { "maxShortTermLufs", "Loudest 3 seconds", "LUFS", 1 }, \
            { "lra", "Loudness range", "LU", 2 }, \
            { "truePeakDb", "True peak", "dBTP", 0.5 }, \
            { "rmsDb", "RMS level", "dBFS", 1 }, \
            { "dynamics.crestDb", "Punch (crest)", "dB", 1 }, \
            { "dynamics.plrDb", "Peak to loudness", "dB", 1 }, \
            { "dynamics.floorDb", "Quietest parts (floor)", "dBFS", 3 }
        #define DAWD_GOAL_BANDS \
            { "bands.0", "Band 31.5 Hz", "dB", 2 }, { "bands.1", "Band 63 Hz", "dB", 2 }, \
            { "bands.2", "Band 125 Hz", "dB", 2 }, { "bands.3", "Band 250 Hz", "dB", 2 }, \
            { "bands.4", "Band 500 Hz", "dB", 2 }, { "bands.5", "Band 1 kHz", "dB", 2 }, \
            { "bands.6", "Band 2 kHz", "dB", 2 }, { "bands.7", "Band 4 kHz", "dB", 2 }, \
            { "bands.8", "Band 8 kHz", "dB", 2 }, { "bands.9", "Band 16 kHz", "dB", 2 }

        std::vector<GoalMetric> metricsOf (const juce::String& op)
        {
            if (op == "analyze")
                return { DAWD_GOAL_LEVELS,
                         { "stereo.widthDb", "Stereo width (side to mid)", "dB", 2 },
                         { "stereo.correlation", "Stereo correlation", "", 0.1 },
                         { "duration", "Length", "s", 1 },
                         DAWD_GOAL_BANDS };

            if (op == "compareReference")
                return { DAWD_GOAL_LEVELS,
                         { "stereo.widthDbDelta", "Stereo width (side to mid)", "dB", 2 },
                         { "stereo.correlationDelta", "Stereo correlation", "", 0.1 },
                         { "articulation.legatoDelta", "Legato (0 short to 1 held)", "", 0.1 },
                         { "articulation.meanPitchDelta", "Average pitch", "semitones", 2 },
                         DAWD_GOAL_BANDS };

            if (op == "describeTimbre")
                return { { "timbre.spectrum.centroidHz", "Brightness (centroid)", "Hz", 200 },
                         { "timbre.spectrum.presenceDb", "Presence", "dB", 3 },
                         { "timbre.spectrum.noise", "Noise share", "", 0.1 },
                         { "timbre.spectrum.roughness", "Roughness", "", 0.1 },
                         { "timbre.envelope.attackMs", "Attack", "ms", 20 },
                         { "timbre.envelope.sustainDb", "Sustain level", "dB", 3 },
                         { "timbre.envelope.releaseMs", "Release", "ms", 50 },
                         { "timbre.ensemble.detuneCents", "Detune", "cents", 5 },
                         { "timbre.stereo.sideMinusMidDb", "Stereo width (side to mid)", "dB", 3 },
                         { "timbre.stereo.correlation", "Stereo correlation", "", 0.1 },
                         { "timbre.reverb.rt60Sec", "Reverb time", "s", 0.5 } };

            // compareVoice and compareDrums give the same numbers per side
            if (op == "describeVoice")
                return { { "voice.legato", "Legato (0 short to 1 held)", "", 0.1 },
                         { "voice.medianNoteBeats", "Note length", "beats", 0.25 },
                         { "voice.notes", "Number of notes", "notes", 4 },
                         { "voice.voices", "Notes at once", "notes", 0.5 },
                         { "voice.gapsPerBar", "Gaps per bar", "gaps", 1 },
                         { "voice.levelHeld", "Level held (share of the bar)", "", 0.1 },
                         { "voice.glideShare", "Notes with glide (share)", "", 0.1 },
                         { "voice.vibratoShare", "Notes with vibrato (share)", "", 0.1 },
                         { "voice.tuneCents", "Tuning", "cents", 10 } };

            if (op == "compareVoice")
                return { { "legato", "Legato (0 short to 1 held)", "", 0.1 },
                         { "medianNoteBeats", "Note length", "beats", 0.25 },
                         { "notes", "Number of notes", "notes", 4 },
                         { "voices", "Notes at once", "notes", 0.5 },
                         { "gapsPerBar", "Gaps per bar", "gaps", 1 },
                         { "levelHeld", "Level held (share of the bar)", "", 0.1 },
                         { "glideShare", "Notes with glide (share)", "", 0.1 },
                         { "vibratoShare", "Notes with vibrato (share)", "", 0.1 },
                         { "tuneCents", "Tuning", "cents", 10 } };

            if (op == "describeDrums")
                return { { "bpm", "Tempo", "BPM", 1 },
                         { "instruments.kick.hits", "Kick hits", "hits", 4 },
                         { "instruments.snare.hits", "Snare hits", "hits", 4 },
                         { "instruments.hatClosed.hits", "Closed hat hits", "hits", 8 },
                         { "instruments.hatOpen.hits", "Open hat hits", "hits", 4 },
                         { "instruments.kick.sound.fundamentalHz", "Kick pitch", "Hz", 10 },
                         { "instruments.snare.sound.bodyHz", "Snare body", "Hz", 20 } };

            if (op == "compareDrums")
                return { { "bpm", "Tempo", "BPM", 1 },
                         { "kick.hits", "Kick hits", "hits", 4 },
                         { "snare.hits", "Snare hits", "hits", 4 },
                         { "hatClosed.hits", "Closed hat hits", "hits", 8 },
                         { "hatOpen.hits", "Open hat hits", "hits", 4 },
                         { "kick.sound.fundamentalHz", "Kick pitch", "Hz", 10 },
                         { "snare.sound.bodyHz", "Snare body", "Hz", 20 } };

            return {};
        }

        #undef DAWD_GOAL_LEVELS
        #undef DAWD_GOAL_BANDS

        bool isCompareOp (const juce::String& op)
        {
            return op.startsWith ("compare");
        }

        const char* sources[] = { "mix", "vocals", "bass", "drums", "other" };

        juce::var err (const juce::String& e)
        {
            return resultObj (false, { { "error", e } });
        }

        juce::File goalFile (DawdContext& ctx)
        {
            return ctx.tree->projectDir.getChildFile ("song-goal.json");
        }

        bool isNumber (const juce::var& v)
        {
            return v.isInt() || v.isInt64() || v.isDouble();
        }

        int idNumber (const juce::var& p)
        {
            auto id = p.getProperty ("id", {}).toString();
            return id.startsWithChar ('g') ? id.substring (1).getIntValue() : 0;
        }

        struct Goal
        {
            juce::String summary;
            juce::Array<juce::var> points;
            juce::var assessments;   // [{at, version, songVersion, node, by, points, next}], the last 20
            int next = 1;
            bool hints = true;       // unidaw checks after the triggers and shows hints
            bool speakUp = false;    // a hint also goes to the agent (level 2)
        };

        Goal readGoal (DawdContext& ctx)
        {
            Goal g;
            auto json = juce::JSON::parse (goalFile (ctx));
            g.summary = json.getProperty ("summary", {}).toString();

            if (auto* list = json.getProperty ("points", {}).getArray())
                for (auto& p : *list)
                    if (p.isObject() && idNumber (p) > 0 && p.getProperty ("text", {}).toString().isNotEmpty())
                        g.points.add (p);

            g.assessments = json.getProperty ("assessments", {});

            if (g.assessments.getArray() == nullptr)
                g.assessments = juce::Array<juce::var>();

            g.next = (int) json.getProperty ("next", 1);
            g.hints = (bool) json.getProperty ("hints", true);
            g.speakUp = (bool) json.getProperty ("speakUp", false);

            for (auto& p : g.points)
                g.next = juce::jmax (g.next, idNumber (p) + 1);

            g.next = juce::jmax (1, g.next);
            return g;
        }

        bool writeGoal (DawdContext& ctx, const Goal& g)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("format", "unidaw-song-goal");
            o->setProperty ("version", 1);
            o->setProperty ("next", g.next);
            o->setProperty ("summary", g.summary);
            o->setProperty ("hints", g.hints);
            o->setProperty ("speakUp", g.speakUp);
            o->setProperty ("points", g.points);
            o->setProperty ("assessments", g.assessments);

            auto f = goalFile (ctx);
            juce::TemporaryFile tmp (f);

            return tmp.getFile().replaceWithText (juce::JSON::toString (juce::var (o)) + "\n")
                && tmp.overwriteTargetFileWithTemporary();
        }

        int indexOf (const juce::Array<juce::var>& list, const juce::String& id)
        {
            for (int i = 0; i < list.size(); ++i)
                if (list[i].getProperty ("id", {}).toString() == id.trim())
                    return i;

            return -1;
        }

        juce::var reply (const Goal& g, std::initializer_list<std::pair<juce::Identifier, juce::var>> extra = {})
        {
            auto r = resultObj (true, extra);
            auto* o = r.getDynamicObject();
            o->setProperty ("summary", g.summary);
            o->setProperty ("hints", g.hints);
            o->setProperty ("speakUp", g.speakUp);
            o->setProperty ("points", g.points);
            o->setProperty ("assessments", g.assessments);
            return r;
        }

        juce::String writeError (DawdContext& ctx)
        {
            return "cannot write " + goalFile (ctx).getFullPathName();
        }

        juce::String checkText (const juce::var& v, juce::String& text)
        {
            text = v.toString().trim();

            if (! v.isString() || text.isEmpty())
                return "the text is empty: say what the song should reach";

            if (text.length() > maxText || text.containsChar ('\n'))
                return "the text is too long: one line, at most " + juce::String (maxText) + " characters";

            return {};
        }

        // A name in the song (section, track): one line, at most 60 characters
        juce::String checkName (const juce::var& v, const juce::String& what, juce::String& out)
        {
            out = v.toString().trim();

            if (! v.isString() || out.isEmpty() || out.length() > maxName || out.containsChar ('\n'))
                return "measure: " + what + " needs a name (one line, at most " + juce::String (maxName) + " characters)";

            return {};
        }

        juce::String unknownKey (const juce::var& obj, const juce::StringArray& known, const juce::String& where)
        {
            for (auto& p : obj.getDynamicObject()->getProperties())
                if (! known.contains (p.name.toString()))
                    return "measure: unknown field " + where + p.name.toString() + " (" + known.joinIntoString (", ") + ")";

            return {};
        }

        // measure {op, against?, on?, metrics, target?, tolerance?}; null = none.
        // The reference is stored by id (it can be renamed); a mark must be
        // one of the reference's marks; section and track are names in the
        // song, checked when the point is measured (they are per node).
        // target: fixed values for the song alone (-14 LUFS), no against.
        juce::String checkMeasure (DawdContext& ctx, const juce::var& m, juce::var& out)
        {
            if (m.isVoid())
            {
                out = juce::var();
                return {};
            }

            const juce::String how = "measure needs {op, against?, on?, metrics: [names], target?: {metric: number}, tolerance?: {metric: number > 0}} or null";

            if (! m.isObject())
                return how;

            if (auto e = unknownKey (m, { "op", "against", "on", "metrics", "target", "tolerance" }, {}); e.isNotEmpty())
                return e;

            auto* o = new juce::DynamicObject();
            juce::var res (o);

            const auto op = m.getProperty ("op", {}).toString();
            juce::StringArray ops;

            for (auto x : measureOps)
                ops.add (x);

            if (! ops.contains (op))
                return "measure: op must be one of " + ops.joinIntoString (", ");

            o->setProperty ("op", op);

            if (m.hasProperty ("against"))
            {
                const auto a = m.getProperty ("against", {});

                if (! a.isObject())
                    return "measure: against needs {reference, mark?, source?} or {section}";

                if (auto e = unknownKey (a, { "reference", "mark", "source", "section" }, "against."); e.isNotEmpty())
                    return e;

                auto* ao = new juce::DynamicObject();
                juce::var av (ao);

                if (a.hasProperty ("reference"))
                {
                    if (a.hasProperty ("section"))
                        return "measure: against is a reference or a section, not both";

                    juce::String error;
                    auto ref = findReference (ctx, a.getProperty ("reference", {}), error);

                    if (ref.isVoid())
                        return "measure: " + error;

                    ao->setProperty ("reference", ref.getProperty ("id", {}));

                    if (a.hasProperty ("mark"))
                    {
                        const auto mark = a.getProperty ("mark", {}).toString().trim();
                        bool found = false;

                        if (auto* marks = ref.getProperty ("marks", {}).getArray())
                            for (auto& x : *marks)
                                found = found || x.getProperty ("id", {}).toString() == mark;

                        if (! found)
                            return "measure: unknown mark " + mark + " of reference \"" + ref.getProperty ("name", {}).toString()
                                 + "\" (listReferences names its marks)";

                        ao->setProperty ("mark", mark);
                    }

                    if (a.hasProperty ("source"))
                    {
                        const auto s = a.getProperty ("source", {}).toString();
                        juce::StringArray known;

                        for (auto x : sources)
                            known.add (x);

                        if (! known.contains (s))
                            return "measure: unknown source: " + s + " (mix, vocals, bass, drums or other)";

                        ao->setProperty ("source", s);
                    }
                }
                else if (a.hasProperty ("section"))
                {
                    if (a.hasProperty ("mark") || a.hasProperty ("source"))
                        return "measure: mark and source belong to a reference";

                    juce::String s;

                    if (auto e = checkName (a.getProperty ("section", {}), "against.section", s); e.isNotEmpty())
                        return e;

                    ao->setProperty ("section", s);
                }
                else
                    return "measure: against needs {reference, mark?, source?} or {section}";

                o->setProperty ("against", av);
            }

            if (m.hasProperty ("on"))
            {
                const auto on = m.getProperty ("on", {});

                if (! on.isObject())
                    return "measure: on needs {section?, track?}";

                if (auto e = unknownKey (on, { "section", "track" }, "on."); e.isNotEmpty())
                    return e;

                auto* oo = new juce::DynamicObject();
                juce::var ov (oo);

                for (auto key : { "section", "track" })
                    if (on.hasProperty (key))
                    {
                        juce::String s;

                        if (auto e = checkName (on.getProperty (key, {}), juce::String ("on.") + key, s); e.isNotEmpty())
                            return e;

                        oo->setProperty (key, s);
                    }

                if (oo->getProperties().size() > 0)
                    o->setProperty ("on", ov);
            }

            auto* metrics = m.getProperty ("metrics", {}).getArray();

            if (metrics == nullptr || metrics->isEmpty() || metrics->size() > maxMetrics)
                return "measure: metrics needs 1.." + juce::String (maxMetrics) + " names, e.g. [\"lufs\", \"dynamics.crestDb\"] (goalMetrics lists them)";

            juce::StringArray names;

            for (auto& x : *metrics)
            {
                const auto n = x.toString().trim();

                if (! x.isString() || n.isEmpty() || n.length() > 40 || ! n.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._"))
                    return "measure: a metric is a name of letters, digits, . and _ (at most 40)";

                names.addIfNotAlreadyThere (n);
            }

            juce::Array<juce::var> mv;

            for (auto& n : names)
                mv.add (n);

            o->setProperty ("metrics", mv);

            if (m.hasProperty ("target"))
            {
                const auto t = m.getProperty ("target", {});

                if (! t.isObject())
                    return "measure: target needs {metric: number}";

                if (o->hasProperty ("against"))
                    return "measure: target is a fixed value for the song alone, against compares with something: one of the two";

                if (isCompareOp (op))
                    return "measure: target works with analyze and the describe ops (" + op + " compares with something)";

                auto* to = new juce::DynamicObject();
                juce::var tv (to);

                for (auto& p : t.getDynamicObject()->getProperties())
                {
                    if (! names.contains (p.name.toString()))
                        return "measure: target of " + p.name.toString() + ", which is not in metrics";

                    if (! isNumber (p.value))
                        return "measure: target of " + p.name.toString() + " must be a number";

                    to->setProperty (p.name, std::round ((double) p.value * 1000.0) / 1000.0);
                }

                if (to->getProperties().size() > 0)
                    o->setProperty ("target", tv);
            }

            if (m.hasProperty ("tolerance"))
            {
                const auto t = m.getProperty ("tolerance", {});

                if (! t.isObject())
                    return "measure: tolerance needs {metric: number > 0}";

                auto* to = new juce::DynamicObject();
                juce::var tv (to);

                for (auto& p : t.getDynamicObject()->getProperties())
                {
                    if (! names.contains (p.name.toString()))
                        return "measure: tolerance of " + p.name.toString() + ", which is not in metrics";

                    if (! isNumber (p.value) || (double) p.value <= 0.0)
                        return "measure: tolerance of " + p.name.toString() + " must be a number > 0";

                    to->setProperty (p.name, std::round ((double) p.value * 1000.0) / 1000.0);
                }

                if (to->getProperties().size() > 0)
                    o->setProperty ("tolerance", tv);
            }

            out = res;
            return {};
        }

        // Point in fixed field order: id, text, measure?, created
        juce::var makePoint (const juce::String& id, const juce::String& text, const juce::var& measure, const juce::var& created)
        {
            auto* p = new juce::DynamicObject();
            p->setProperty ("id", id);
            p->setProperty ("text", text);

            if (! measure.isVoid())
                p->setProperty ("measure", measure);

            p->setProperty ("created", created);
            return juce::var (p);
        }
    }

    namespace
    {
        juce::var speakUpInfo (DawdContext& ctx);
        void hintPointChanged (DawdContext& ctx, const juce::String& id);
    }

    juce::var opSongGoal (DawdContext& ctx, const juce::var&)
    {
        return reply (readGoal (ctx), { { "speakUpTurns", speakUpInfo (ctx) } });
    }

    // goalMetrics: the metrics per measure op, for the measure form and
    // the agent; target = the op can measure against a fixed value
    juce::var opGoalMetrics (DawdContext&, const juce::var&)
    {
        juce::Array<juce::var> ops;

        for (auto op : measureOps)
        {
            juce::Array<juce::var> list;

            for (auto& x : metricsOf (op))
            {
                auto* m = new juce::DynamicObject();
                m->setProperty ("name", x.name);
                m->setProperty ("label", x.label);
                m->setProperty ("unit", x.unit);
                m->setProperty ("tolerance", x.tolerance);
                list.add (juce::var (m));
            }

            auto* o = new juce::DynamicObject();
            o->setProperty ("op", op);
            o->setProperty ("target", ! isCompareOp (op));
            o->setProperty ("metrics", list);
            ops.add (juce::var (o));
        }

        return resultObj (true, { { "ops", ops } });
    }

    // setSongGoal {summary?, hints?, speakUp?}: summary "" clears it; hints
    // (unidaw checks after the triggers, default on) and speakUp (a hint also
    // goes to the agent, default off) are switches
    juce::var opSetSongGoal (DawdContext& ctx, const juce::var& cmd)
    {
        const bool switches = cmd.hasProperty ("hints") || cmd.hasProperty ("speakUp");

        if ((! cmd.hasProperty ("summary") && ! switches) || (cmd.hasProperty ("summary") && ! cmd.getProperty ("summary", {}).isString()))
            return err ("no summary: one or two sentences on what the song should become (\"\" clears it)");

        for (auto key : { "hints", "speakUp" })
            if (cmd.hasProperty (key) && ! cmd.getProperty (key, {}).isBool())
                return err (juce::String (key) + " is true or false");

        auto g = readGoal (ctx);
        const auto summary = cmd.getProperty ("summary", g.summary).toString().trim();

        if (summary.length() > maxSummary)
            return err ("the summary is too long: at most " + juce::String (maxSummary) + " characters");

        g.summary = summary;
        g.hints = (bool) cmd.getProperty ("hints", g.hints);
        g.speakUp = (bool) cmd.getProperty ("speakUp", g.speakUp);

        if (! writeGoal (ctx, g))
            return err (writeError (ctx));

        return reply (g);
    }

    // setGoalPoint {text, measure?} adds a point; {id, text?, measure?}
    // changes one (measure: null removes it)
    juce::var opSetGoalPoint (DawdContext& ctx, const juce::var& cmd)
    {
        auto g = readGoal (ctx);

        if (! cmd.hasProperty ("id"))
        {
            juce::String text;

            if (! cmd.hasProperty ("text"))
                return err ("no text: say what the song should reach (or id to change a point)");

            if (auto e = checkText (cmd.getProperty ("text", {}), text); e.isNotEmpty())
                return err (e);

            if (g.points.size() >= maxPoints)
                return err ("the goal has " + juce::String (maxPoints) + " points already: delete one first");

            juce::var measure;

            if (auto e = checkMeasure (ctx, cmd.getProperty ("measure", {}), measure); e.isNotEmpty())
                return err (e);

            auto p = makePoint ("g" + juce::String (g.next++), text, measure, juce::Time::getCurrentTime().toISO8601 (true));
            g.points.add (p);

            if (! writeGoal (ctx, g))
                return err (writeError (ctx));

            if (! measure.isVoid())
                hintPointChanged (ctx, p.getProperty ("id", {}).toString());

            return reply (g, { { "point", p } });
        }

        const auto id = cmd.getProperty ("id", {}).toString();
        const int at = indexOf (g.points, id);

        if (at < 0)
            return err ("unknown goal point: " + id + " (songGoal names them)");

        if (! cmd.hasProperty ("text") && ! cmd.hasProperty ("measure"))
            return err ("nothing to change: text or measure");

        const auto& old = g.points.getReference (at);
        auto text = old.getProperty ("text", {}).toString();
        auto measure = old.getProperty ("measure", {});

        if (cmd.hasProperty ("text"))
            if (auto e = checkText (cmd.getProperty ("text", {}), text); e.isNotEmpty())
                return err (e);

        if (cmd.hasProperty ("measure"))
            if (auto e = checkMeasure (ctx, cmd.getProperty ("measure", {}), measure); e.isNotEmpty())
                return err (e);

        const bool newMeasure = ! measure.isVoid() && juce::JSON::toString (measure) != juce::JSON::toString (old.getProperty ("measure", {}));
        auto p = makePoint (id.trim(), text, measure, old.getProperty ("created", {}));
        g.points.set (at, p);

        if (! writeGoal (ctx, g))
            return err (writeError (ctx));

        if (newMeasure)
            hintPointChanged (ctx, id.trim());

        return reply (g, { { "point", p } });
    }

    // deleteGoalPoint {id}: the id is not used again
    juce::var opDeleteGoalPoint (DawdContext& ctx, const juce::var& cmd)
    {
        if (! cmd.hasProperty ("id"))
            return err ("no id: the goal point to delete (songGoal names them)");

        auto g = readGoal (ctx);
        const auto id = cmd.getProperty ("id", {}).toString();
        const int at = indexOf (g.points, id);

        if (at < 0)
            return err ("unknown goal point: " + id + " (songGoal names them)");

        auto gone = g.points[at];
        g.points.remove (at);

        if (! writeGoal (ctx, g))
            return err (writeError (ctx));

        return reply (g, { { "point", gone } });
    }
    // ---- measureGoal / saveAssessment ----------------------------------------
    namespace
    {
        const char* statuses[] = { "met", "close", "far", "unknown" };

        double round2 (double x)
        {
            return std::round (x * 100.0) / 100.0;
        }

        // A metric is a path into the op's reply ("lufs", "dynamics.crestDb",
        // "bands.3"); an array index takes the element, a band {hz, db} its db
        juce::var atPath (const juce::var& reply, const juce::String& path)
        {
            juce::var cur = reply;

            for (auto& seg : juce::StringArray::fromTokens (path, ".", {}))
            {
                if (auto* a = cur.getArray())
                {
                    if (! seg.containsOnly ("0123456789") || seg.getIntValue() >= a->size())
                        return {};

                    cur = (*a)[seg.getIntValue()];
                }
                else if (cur.isObject())
                    cur = cur.getProperty (seg, {});
                else
                    return {};
            }

            if (cur.isObject() && isNumber (cur.getProperty ("db", {})))
                cur = cur.getProperty ("db", {});

            return isNumber (cur) ? cur : juce::var();
        }

        // The numbers of a reply by path, for the error on an unknown metric
        void numberPaths (const juce::var& v, const juce::String& prefix, juce::StringArray& out)
        {
            if (out.size() >= 40)
                return;

            if (isNumber (v))
                out.add (prefix);
            else if (auto* a = v.getArray())
            {
                if (! a->isEmpty() && isNumber (atPath (v, "0")))
                    out.add (prefix + ".0.." + juce::String (a->size() - 1));
            }
            else if (auto* o = v.getDynamicObject())
                for (auto& p : o->getProperties())
                    if (p.name.toString() != "version" && p.name.toString() != "ok")
                        numberPaths (p.value, prefix.isEmpty() ? p.name.toString() : prefix + "." + p.name.toString(), out);
        }

        juce::var objOf (std::initializer_list<std::pair<juce::Identifier, juce::var>> props)
        {
            auto* o = new juce::DynamicObject();

            for (auto& [k, v] : props)
                if (! v.isVoid())
                    o->setProperty (k, v);

            return juce::var (o);
        }

        // Runs the measure of one point: the op on the song (on), for a
        // compare op the other side inside its command, for analyze and the
        // describe ops a second run on the other side; the metric is then
        // song - other, for a target song - target, for compareVoice/compareDrums
        // yours - reference. status from the tolerance: met (all inside), close
        // (inside twice), far, unknown (not measurable).
        juce::var measurePoint (DawdContext& ctx, const juce::var& p)
        {
            const auto m = p.getProperty ("measure", {});
            const auto op = m.getProperty ("op", {}).toString();
            const auto on = m.getProperty ("on", {});
            const auto against = m.getProperty ("against", {});
            auto* res = new juce::DynamicObject();
            juce::var rv (res);
            res->setProperty ("id", p.getProperty ("id", {}));
            res->setProperty ("op", op);

            auto unknown = [&] (const juce::String& note)
            {
                res->setProperty ("status", "unknown");
                res->setProperty ("note", note);
                return rv;
            };

            juce::var cmd = objOf ({ { "section", on.getProperty ("section", {}) }, { "track", on.getProperty ("track", {}) } });
            juce::var other;   // second run (analyze, describe ops)
            auto* c = cmd.getDynamicObject();

            if (against.hasProperty ("reference"))
            {
                auto side = objOf ({ { "reference", against.getProperty ("reference", {}) }, { "mark", against.getProperty ("mark", {}) },
                                     { "source", against.getProperty ("source", {}) } });

                if (op == "compareReference")
                    for (auto& x : side.getDynamicObject()->getProperties())
                        c->setProperty (x.name, x.value);
                else if (isCompareOp (op))
                    c->setProperty ("reference", side);
                else
                    other = side;
            }
            else if (against.hasProperty ("section"))
            {
                auto side = objOf ({ { "section", against.getProperty ("section", {}) }, { "track", on.getProperty ("track", {}) } });

                if (op == "compareReference")
                    return unknown ("compareReference compares with a reference song: against a section works with analyze and the describe ops");

                if (isCompareOp (op))
                    c->setProperty ("reference", side);
                else
                    other = side;
            }
            else if (isCompareOp (op))
                return unknown (op + " needs something to compare with: set against (a reference or a section)");

            // The values are needed now, not a job for a long song
            c->setProperty ("background", false);

            if (! other.isVoid())
                other.getDynamicObject()->setProperty ("background", false);

            auto own = executeOp (ctx, op, cmd);

            if (! (bool) own.getProperty ("ok", false))
                return unknown (op + ": " + own.getProperty ("error", "failed").toString());

            juce::var theirs;

            if (! other.isVoid())
            {
                theirs = executeOp (ctx, op, other);

                if (! (bool) theirs.getProperty ("ok", false))
                    return unknown (op + " on the other side: " + theirs.getProperty ("error", "failed").toString());
            }

            auto* metrics = new juce::DynamicObject();
            auto* values = new juce::DynamicObject();
            res->setProperty ("metrics", juce::var (metrics));
            const auto tolerance = m.getProperty ("tolerance", {});
            const auto target = m.getProperty ("target", {});
            juce::StringArray missing, silent, known;

            for (auto& x : metricsOf (op))
                known.add (x.name);

            double worst = 0.0;   // distance / tolerance
            bool judged = false;

            for (auto& name : *m.getProperty ("metrics", {}).getArray())
            {
                const auto key = name.toString();
                auto v = isCompareOp (op) ? atPath (own.getProperty ("diff", {}), key) : atPath (own, key);
                juce::var from = theirs.isVoid() ? target.getProperty (key, {}) : atPath (theirs, key);

                if (v.isVoid() && own.hasProperty ("yours"))   // compareVoice, compareDrums
                {
                    v = atPath (own.getProperty ("yours", {}), key);
                    from = atPath (own.getProperty ("reference", {}), key);

                    if (from.isVoid())
                        v = juce::var();
                }

                if (v.isVoid())
                    v = atPath (own, key);

                if (v.isVoid() || (! theirs.isVoid() && from.isVoid()))
                {
                    (known.contains (key) ? silent : missing).add (key);
                    metrics->setProperty (key, juce::var());
                    continue;
                }

                double d = v;

                if (! from.isVoid())
                {
                    values->setProperty (key, juce::Array<juce::var> { round2 (v), round2 (from) });
                    d -= (double) from;
                }

                metrics->setProperty (key, round2 (d));

                if ((against.isObject() || target.hasProperty (key)) && tolerance.hasProperty (key))
                {
                    worst = juce::jmax (worst, std::abs (d) / (double) tolerance.getProperty (key, 1.0));
                    judged = true;
                }
            }

            if (values->getProperties().size() > 0)
                res->setProperty ("values", juce::var (values));   // metric: [song, other side or target]

            if (! missing.isEmpty())
            {
                juce::StringArray gives;
                numberPaths (isCompareOp (op) && own.hasProperty ("diff") ? own.getProperty ("diff", {}) : own, {}, gives);
                return unknown ("unknown metric " + missing.joinIntoString (", ") + ": " + op + " gives " + gives.joinIntoString (", "));
            }

            if (! silent.isEmpty())
                return unknown ("no value for " + silent.joinIntoString (", ") + ": nothing to measure there (silence, no notes, or a missing analysis model)");

            if (! against.isObject() && ! target.isObject())
                return unknown ("nothing to compare with: the values are yours to judge (or set against or a target)");

            if (! judged)
                return unknown ("no tolerance: the numbers are yours to judge (or set a tolerance per metric)");

            res->setProperty ("status", worst <= 1.0 ? "met" : worst <= 2.0 ? "close" : "far");
            return rv;
        }

        struct GoalMeasure : JobWork
        {
            juce::File dir;
            int version = 0, node = 0;
            juce::String songVersion;
            juce::Array<juce::var> points;     // the points to measure
            juce::Array<juce::var> results;    // one per point, in order
            int at = 0;
        };

        void finishMeasure (Job& job, const juce::var& result, const juce::String& error)
        {
            {
                const std::lock_guard<std::mutex> sl (job.lock);
                job.result = result;
                job.error = error;
            }

            job.work = nullptr;
            job.progress = 1.0;
            job.done = true;
        }

        // One point per message: commands run in between (the render holds
        // the message thread only for one measure)
        void measureStep (DawdContext& ctx, std::weak_ptr<Job> weak)
        {
            juce::MessageManager::callAsync ([&ctx, weak]
            {
                auto job = weak.lock();

                if (job == nullptr || job->done || job->work == nullptr)
                    return;

                auto& w = static_cast<GoalMeasure&> (*job->work);

                if (job->cancel)
                    return finishMeasure (*job, {}, "cancelled");

                if (! ctx.tree || ctx.tree->projectDir != w.dir)
                    return finishMeasure (*job, {}, "the project changed while measuring: run measureGoal again");

                if (songVersion (ctx) != w.songVersion)
                    return finishMeasure (*job, {}, "the song changed while measuring: run measureGoal again");

                if (w.at < w.points.size())
                {
                    const auto& p = w.points.getReference (w.at);
                    w.results.set (w.at, p.hasProperty ("measure") ? measurePoint (ctx, p)
                                                                 : objOf ({ { "id", p.getProperty ("id", {}) }, { "status", "unknown" },
                                                                            { "note", "no measure: judge it yourself" } }));
                    ++w.at;
                    job->progress = (double) w.at / (double) w.points.size();
                }

                if (w.at < w.points.size() && songVersion (ctx) == w.songVersion)
                    return measureStep (ctx, weak);

                if (songVersion (ctx) != w.songVersion)
                    return finishMeasure (*job, {}, "the song changed while measuring: run measureGoal again");

                int measured = 0;

                for (auto& r : w.results)
                    measured += r.hasProperty ("metrics") ? 1 : 0;

                finishMeasure (*job, objOf ({ { "project", w.dir.getFullPathName() }, { "version", w.version },
                                              { "songVersion", w.songVersion }, { "node", w.node },
                                              { "measured", measured }, { "points", w.results } }), {});
            });
        }

        // The last finished measureGoal of this project and song version
        juce::var lastMeasure (DawdContext& ctx)
        {
            juce::var best;
            int bestNo = -1;

            for (auto& [id, j] : ctx.jobs->jobs)
            {
                if (j->kind != "measureGoal" || ! j->done || id.substring (1).getIntValue() <= bestNo)
                    continue;

                const std::lock_guard<std::mutex> sl (j->lock);

                if (j->error.isEmpty() && j->result.getProperty ("songVersion", {}).toString() == songVersion (ctx)
                    && j->result.getProperty ("project", {}).toString() == ctx.tree->projectDir.getFullPathName())
                {
                    best = j->result;
                    bestNo = id.substring (1).getIntValue();
                }
            }

            return best;
        }

        juce::String checkNote (const juce::var& v, const juce::String& what, juce::String& out)
        {
            out = v.toString().trim();

            if (! v.isString() || out.length() > maxNote)
                return what + " is a text of at most " + juce::String (maxNote) + " characters";

            return {};
        }
    }

    // measureGoal {points?: [ids]}: a job (jobStatus) that measures each
    // point with its measure, one point per step; read-only
    juce::var opMeasureGoal (DawdContext& ctx, const juce::var& cmd)
    {
        auto g = readGoal (ctx);
        auto work = std::make_shared<GoalMeasure>();

        if (cmd.hasProperty ("points"))
        {
            auto* ids = cmd.getProperty ("points", {}).getArray();

            if (ids == nullptr || ids->isEmpty())
                return err ("points needs a list of goal point ids, e.g. [\"g1\"] (or leave it out for all)");

            for (auto& id : *ids)
            {
                const int at = indexOf (g.points, id.toString());

                if (at < 0)
                    return err ("unknown goal point: " + id.toString() + " (songGoal names them)");

                work->points.addIfNotAlreadyThere (g.points[at]);
            }
        }
        else
            work->points = g.points;

        if (work->points.isEmpty())
            return err ("the goal has no points yet: add them with setGoalPoint");

        work->dir = ctx.tree->projectDir;
        work->version = ctx.stateVersion;
        work->songVersion = songVersion (ctx);
        work->node = ctx.tree->current;
        work->results.resize (work->points.size());

        auto job = ctx.jobs->create ("measureGoal");
        job->onMessageThread = true;
        job->work = work;
        measureStep (ctx, job);
        return jobVar (*job);
    }

    // saveAssessment {points?: [{id, status?, note?}], next?: [{text,
    // point?}]}: the agent's judgement as a new assessment (the last 20
    // stay); the metrics of a measureGoal of the same song version join it
    juce::var opSaveAssessment (DawdContext& ctx, const juce::var& cmd)
    {
        auto g = readGoal (ctx);
        const auto* given = cmd.getProperty ("points", {}).getArray();
        const auto* steps = cmd.getProperty ("next", {}).getArray();

        if ((cmd.hasProperty ("points") && given == nullptr) || (cmd.hasProperty ("next") && steps == nullptr)
            || ((given == nullptr || given->isEmpty()) && (steps == nullptr || steps->isEmpty())))
            return err ("nothing to save: points [{id, status?, note?}] and/or next [{text, point?}]");

        juce::StringArray known;

        for (auto x : statuses)
            known.add (x);

        std::map<juce::String, juce::var> judged;

        if (given != nullptr)
            for (auto& x : *given)
            {
                const auto id = x.getProperty ("id", {}).toString().trim();

                if (! x.isObject() || indexOf (g.points, id) < 0)
                    return err ("unknown goal point: " + id + " (songGoal names them)");

                for (auto& f : x.getDynamicObject()->getProperties())
                    if (f.name.toString() != "id" && f.name.toString() != "status" && f.name.toString() != "note")
                        return err ("unknown field of a point: " + f.name.toString() + " (id, status, note)");

                if (x.hasProperty ("status") && ! known.contains (x.getProperty ("status", {}).toString()))
                    return err ("status of " + id + " must be one of " + known.joinIntoString (", "));

                juce::String note;

                if (x.hasProperty ("note"))
                    if (auto e = checkNote (x.getProperty ("note", {}), "the note of " + id, note); e.isNotEmpty())
                        return err (e);

                judged[id] = objOf ({ { "status", x.getProperty ("status", {}) }, { "note", note.isEmpty() ? juce::var() : juce::var (note) } });
            }

        juce::Array<juce::var> next;

        if (steps != nullptr)
        {
            if (steps->size() > maxNext)
                return err ("at most " + juce::String (maxNext) + " next steps");

            for (auto& x : *steps)
            {
                juce::String text;

                if (! x.isObject())
                    return err ("a next step needs {text, point?}");

                if (auto e = checkText (x.getProperty ("text", {}), text); e.isNotEmpty())
                    return err ("next step: " + e.replace ("say what the song should reach", "say what to do"));

                const auto point = x.getProperty ("point", {}).toString();

                if (x.hasProperty ("point") && indexOf (g.points, point) < 0)
                    return err ("next step: unknown goal point: " + point + " (songGoal names them)");

                next.add (objOf ({ { "text", text }, { "point", x.hasProperty ("point") ? juce::var (point.trim()) : juce::var() } }));
            }
        }

        // The measured metrics of this version join the judgement
        const auto measure = lastMeasure (ctx);
        std::map<juce::String, juce::var> measured;

        if (auto* list = measure.getProperty ("points", {}).getArray())
            for (auto& x : *list)
                measured[x.getProperty ("id", {}).toString()] = x;

        juce::Array<juce::var> points;

        for (auto& p : g.points)
        {
            const auto id = p.getProperty ("id", {}).toString();
            const auto j = judged.count (id) ? judged[id] : juce::var();
            const auto ms = measured.count (id) ? measured[id] : juce::var();
            auto status = j.getProperty ("status", ms.getProperty ("status", "unknown"));
            auto note = j.getProperty ("note", ms.getProperty ("note", {}));
            points.add (objOf ({ { "id", id }, { "status", status }, { "metrics", ms.getProperty ("metrics", {}) }, { "note", note } }));
        }

        auto entry = objOf ({ { "at", juce::Time::getCurrentTime().toISO8601 (true) }, { "version", ctx.stateVersion },
                              { "songVersion", songVersion (ctx) },
                              { "node", ctx.tree->current }, { "by", "agent" }, { "points", points }, { "next", next } });

        auto* list = g.assessments.getArray();
        list->add (entry);

        while (list->size() > maxAssessments)
            list->remove (0);

        if (! writeGoal (ctx, g))
            return err (writeError (ctx));

        auto r = reply (g, { { "assessment", entry } });

        if (measure.isVoid())
            r.getDynamicObject()->setProperty ("note", "no measureGoal of this song version: saved without metrics (measureGoal, then saveAssessment)");

        return r;
    }
}

// ---- Hints (docs/producer-agent-concept.md, section 6) ------------------------
namespace dawd
{
    // Level 1: after a trigger unidaw measures the goal points itself and puts
    // a hint into the chat when a status changed. Triggers: playback stopped
    // after a section was played to its end (its points), 60 s without a song
    // change after own changes (the points the changes touched), a measure
    // set by the user (that point, always). Never while playing or recording
    // or while the agent works, one check at a time; a play, a record or a
    // message to the agent cancels a running check (a song change fails it
    // by itself), its points come back. No hint for a point with the status
    // it had at its last hint. Level 2 ("Speak up"): deliverHint also sends
    // the hint to the agent, at most one turn per 2 minutes and 20 per session.
    struct GoalHints : public juce::Timer
    {
        explicit GoalHints (DawdContext& c) : ctx (c) {}

        DawdContext& ctx;
        juce::File dir;                                 // the project the state below belongs to
        bool wasPlaying = false, recorded = false;      // the running pass, recorded = a record (the take hint covers it)
        double playFrom = 0, playMax = 0;
        juce::uint32 lastChange = 0;                    // last song change (user or agent)
        bool userChanged = false;                       // a change of the user waits for the quiet
        juce::Array<juce::var> touched;                 // the changes of the user since the last quiet check
        std::map<juce::String, juce::String> pending;   // point id -> trigger (played | quiet | measure)
        juce::StringArray playedSections;               // sections of the trigger played
        std::map<juce::String, juce::String> hinted;    // point id -> status of its last hint
        juce::String job;                               // the running measureGoal
        std::map<juce::String, juce::String> checking;  // its points -> trigger
        juce::StringArray checkingSections;

        // Speak up, the whole session (while unidaw runs)
        int autoTurns = 0, autoTurn = 0;
        juce::uint32 lastAuto = 0;

        static int envSeconds (const char* name, int fallback)
        {
            auto v = juce::SystemStats::getEnvironmentVariable (name, {});
            return v.isNotEmpty() ? juce::jmax (1, v.getIntValue()) : fallback;
        }

        const juce::uint32 quietMs = (juce::uint32) envSeconds ("UNIDAW_HINT_QUIET_SEC", 60) * 1000;
        const juce::uint32 gapMs = (juce::uint32) envSeconds ("UNIDAW_SPEAKUP_GAP_SEC", 120) * 1000;
        static constexpr int maxAutoTurns = 20;

        void reset()
        {
            cancelJob (false);
            wasPlaying = recorded = userChanged = false;
            touched.clear();
            pending.clear();
            playedSections.clear();
            hinted.clear();
            checking.clear();
        }

        std::shared_ptr<Job> runningJob()
        {
            if (job.isEmpty())
                return nullptr;

            auto it = ctx.jobs->jobs.find (job);
            return it == ctx.jobs->jobs.end() ? nullptr : it->second;
        }

        // A user action stops the check; its points come back (keep = true)
        void cancelJob (bool keep)
        {
            if (auto j = runningJob())
                j->cancel = true;

            if (keep)
                requeue();

            job = {};
            checking.clear();
        }

        void requeue()
        {
            for (auto& [id, why] : checking)
                pending.insert ({ id, why });

            playedSections.addArray (checkingSections);
            playedSections.removeDuplicates (false);
        }

        void queue (const juce::String& id, const juce::String& why)
        {
            // a measure trigger wins: its first status always shows
            if (pending.count (id) == 0 || why == "measure")
                pending[id] = why;
        }

        void timerCallback() override
        {
            if (ctx.addressDepth > 0)
                return;   // a parked project is swapped in: next round

            if (! ctx.tree || ctx.edit == nullptr)
            {
                if (dir != juce::File())
                    reset();

                dir = juce::File();
                return;
            }

            if (ctx.tree->projectDir != dir)
            {
                reset();
                dir = ctx.tree->projectDir;
            }

            auto& transport = ctx.edit->getTransport();

            if (transport.isPlaying() || isRecording (ctx))
            {
                const double pos = transport.getPosition().inSeconds();

                if (! wasPlaying)
                {
                    playFrom = playMax = pos;
                    recorded = false;
                }

                wasPlaying = true;
                playMax = juce::jmax (playMax, pos);
                recorded = recorded || isRecording (ctx);

                if (job.isNotEmpty())
                    cancelJob (true);

                return;
            }

            if (wasPlaying)
            {
                wasPlaying = false;

                if (! recorded)
                    playStopped();
            }

            if (userChanged && juce::Time::getMillisecondCounter() - lastChange >= quietMs)
            {
                userChanged = false;
                quietReached();
            }

            if (job.isNotEmpty())
            {
                if (ctx.agent->busy())
                    return cancelJob (true);

                if (auto j = runningJob(); j == nullptr || j->done)
                    finishCheck (j);

                return;
            }

            if (! pending.empty() && ! ctx.agent->busy())
                startCheck();
        }

        // Sections played to their end (the poll may miss the last 0.25 s)
        void playStopped()
        {
            const double slack = 0.5;
            auto g = readGoal (ctx);

            for (auto* s : sortedSections (*ctx.edit))
            {
                const auto range = s->getPosition().time;
                const double end = range.getEnd().inSeconds();

                if (! (playFrom < end - slack && playMax >= end - slack))
                    continue;

                bool any = false;

                for (auto& p : g.points)
                    if (p.hasProperty ("measure")
                        && p.getProperty ("measure", {}).getProperty ("on", {}).getProperty ("section", {}).toString() == s->getName())
                    {
                        queue (p.getProperty ("id", {}).toString(), "played");
                        any = true;
                    }

                if (any)
                    playedSections.addIfNotAlreadyThere (s->getName());
            }
        }

        // A change touches a point unless both name another track or section
        static bool touches (const juce::var& change, const juce::var& point)
        {
            const auto on = point.getProperty ("measure", {}).getProperty ("on", {});

            for (auto key : { "track", "section" })
            {
                const auto a = change.getProperty (key, {}).toString(), b = on.getProperty (key, {}).toString();

                if (a.isNotEmpty() && b.isNotEmpty() && a != b)
                    return false;
            }

            return true;
        }

        void quietReached()
        {
            auto g = readGoal (ctx);

            for (auto& p : g.points)
                if (p.hasProperty ("measure"))
                    for (auto& c : touched)
                        if (touches (c, p))
                        {
                            queue (p.getProperty ("id", {}).toString(), "quiet");
                            break;
                        }

            touched.clear();
        }

        void startCheck()
        {
            auto g = readGoal (ctx);

            if (! g.hints)
            {
                pending.clear();
                playedSections.clear();
                return;
            }

            juce::Array<juce::var> ids;
            checking.clear();

            for (auto& [id, why] : pending)
                if (const int at = indexOf (g.points, id); at >= 0 && g.points[at].hasProperty ("measure"))
                {
                    ids.add (id);
                    checking[id] = why;
                }

            checkingSections = playedSections;
            pending.clear();
            playedSections.clear();

            if (ids.isEmpty())
                return;

            auto r = executeOp (ctx, "measureGoal", objOf ({ { "points", ids } }));

            if ((bool) r.getProperty ("ok", false))
                job = r.getProperty ("job", {}).toString();
            else
                checking.clear();
        }

        void finishCheck (std::shared_ptr<Job> j)
        {
            juce::var result;
            juce::String error = "gone";

            if (j != nullptr)
            {
                const std::lock_guard<std::mutex> sl (j->lock);
                result = j->result;
                error = j->error;
            }

            job = {};

            if (error.isNotEmpty())
            {
                // The song changed or the user cancelled: measure again later
                if (error == "cancelled" || error.startsWith ("the song changed"))
                    requeue();

                checking.clear();
                return;
            }

            auto g = readGoal (ctx);
            std::map<juce::String, juce::String> assessed;

            if (auto* list = g.assessments.getArray(); list != nullptr && ! list->isEmpty())
                if (auto* pts = list->getLast().getProperty ("points", {}).getArray())
                    for (auto& p : *pts)
                        assessed[p.getProperty ("id", {}).toString()] = p.getProperty ("status", {}).toString();

            juce::Array<juce::var> changed;
            juce::StringArray parts, why;

            if (auto* pts = result.getProperty ("points", {}).getArray())
                for (auto& r : *pts)
                {
                    const auto id = r.getProperty ("id", {}).toString();
                    const auto status = r.getProperty ("status", {}).toString();
                    const auto trigger = checking.count (id) ? checking[id] : juce::String ("quiet");
                    const auto was = hinted.count (id) ? hinted[id] : assessed.count (id) ? assessed[id] : juce::String();
                    const int at = indexOf (g.points, id);

                    if (at < 0 || (hinted.count (id) && hinted[id] == status))
                        continue;

                    if (trigger != "measure" && (status == "unknown" || status == was))
                        continue;

                    hinted[id] = status;
                    const auto& point = g.points.getReference (at);
                    const auto tol = point.getProperty ("measure", {}).getProperty ("tolerance", {});
                    juce::StringArray nums;

                    const auto target = point.getProperty ("measure", {}).getProperty ("target", {});

                    if (auto* m = r.getProperty ("metrics", {}).getDynamicObject())
                        for (auto& x : m->getProperties())
                            if (! x.value.isVoid())
                                nums.add (x.name.toString() + " "
                                          + (target.hasProperty (x.name) ? juce::String ((double) r.getProperty ("values", {}).getProperty (x.name, {})[0])
                                                                               + ", target " + juce::String ((double) target.getProperty (x.name, {}))
                                                                         : ((double) x.value > 0 ? "+" : "") + juce::String ((double) x.value))
                                          + (tol.hasProperty (x.name) ? " (" + juce::String::fromUTF8 ("±") + juce::String ((double) tol.getProperty (x.name, {})) + ")" : ""));

                    juce::String t = id + " \"" + point.getProperty ("text", {}).toString() + "\" is " + status
                                   + (was.isNotEmpty() && was != status ? " now (was " + was + ")" : "");

                    if (! nums.isEmpty())
                        t << ": " << nums.joinIntoString (", ") << (status == "unknown" ? " - " + r.getProperty ("note", {}).toString() : juce::String());
                    else if (r.hasProperty ("note"))
                        t << ": " << r.getProperty ("note", {}).toString();

                    parts.add (t);
                    why.addIfNotAlreadyThere (trigger);
                    changed.add (objOf ({ { "id", id }, { "text", point.getProperty ("text", {}) }, { "status", status },
                                          { "was", was.isNotEmpty() ? juce::var (was) : juce::var() },
                                          { "metrics", r.getProperty ("metrics", {}) }, { "note", r.getProperty ("note", {}) } }));
                }

            if (changed.isEmpty())
            {
                checking.clear();
                return;
            }

            juce::StringArray after;

            if (why.contains ("played"))
                after.add ("after playing " + checkingSections.joinIntoString (", "));
            if (why.contains ("quiet"))
                after.add ("after your changes");
            if (why.contains ("measure"))
                after.add ("of the new measure");

            auto* ev = new juce::DynamicObject();
            ev->setProperty ("kind", "goal");
            ev->setProperty ("trigger", why.joinIntoString (","));
            ev->setProperty ("ok", true);
            ev->setProperty ("points", changed);
            ev->setProperty ("text", "Goal check " + after.joinIntoString (" and ") + ": " + parts.joinIntoString ("; ") + ".");
            checking.clear();
            deliverHint (ctx, ev, "Look at this goal check and tell me in two sentences what to change next.");
        }
    };

    void startGoalHints (DawdContext& ctx)
    {
        if (ctx.goalHints != nullptr)
            return;

        ctx.goalHints = std::make_shared<GoalHints> (ctx);
        ctx.goalHints->startTimer (250);
    }

    bool goalHintsOn (DawdContext& ctx)
    {
        return ! ctx.tree || readGoal (ctx).hints;
    }

    void goalHintsChange (DawdContext& ctx, const juce::var& change)
    {
        auto* h = ctx.goalHints.get();

        if (h == nullptr || ctx.addressDepth > 0 || ! ctx.tree || ctx.tree->projectDir != h->dir)
            return;

        h->lastChange = juce::Time::getMillisecondCounter();

        if (change.isObject())   // a change of the user (not the agent)
        {
            h->userChanged = true;
            h->touched.add (change);
        }
    }

    void deliverHint (DawdContext& ctx, juce::DynamicObject* ev, const juce::String& ask)
    {
        juce::var keep (ev);
        ev->setProperty ("ask", ask);

        // The chat outlives the project: the UI shows a hint only with its song
        if (ctx.tree)
            ev->setProperty ("project", ctx.tree->projectDir.getFullPathName());

        auto* h = ctx.goalHints.get();

        if (h == nullptr || ! ctx.tree || ! readGoal (ctx).speakUp || ! (bool) ev->getProperty ("ok"))
            return ctx.agent->hint (ev);

        const auto now = juce::Time::getMillisecondCounter();
        juce::String held;

        if (! ctx.agent->running())
            held = "the chat is not started";
        else if (ctx.agent->busy())
            held = "the agent is busy";
        else if (h->autoTurns >= GoalHints::maxAutoTurns)
            held = juce::String (GoalHints::maxAutoTurns) + " automatic turns in this session";
        else if (h->lastAuto != 0 && now - h->lastAuto < h->gapMs)
            held = "one automatic turn per " + juce::String (h->gapMs / 1000) + " s: next in "
                 + juce::String ((h->gapMs - (now - h->lastAuto) + 999) / 1000) + " s";

        ev->setProperty ("speakUp", held.isEmpty() ? juce::String ("sent") : held);
        ctx.agent->hint (ev);

        if (held.isNotEmpty())
            return;

        auto r = executeOp (ctx, "agentSend", objOf ({ { "text", ask }, { "context", "Hint: " + ev->getProperty ("text").toString() } }));

        if ((bool) r.getProperty ("ok", false))
        {
            h->autoTurns++;
            h->lastAuto = now;
            h->autoTurn = (int) r.getProperty ("turn", 0);
            ev->setProperty ("sentTurn", h->autoTurn);
            ev->setProperty ("sentMessage", r.getProperty ("message", 0));   // the UI waits for its answer
        }
    }

    namespace
    {
        void hintPointChanged (DawdContext& ctx, const juce::String& id)
        {
            // A measure the agent set: it measures itself
            if (auto* h = ctx.goalHints.get(); h != nullptr && ctx.chatTurn == 0 && ctx.addressDepth == 0)
            {
                h->hinted.erase (id);
                h->queue (id, "measure");
            }
        }

        // Speak up in the songGoal reply: turns used, limits, wait, the cost
        // of the last automatic turn as the CLI reported it
        juce::var speakUpInfo (DawdContext& ctx)
        {
            auto* h = ctx.goalHints.get();

            if (h == nullptr)
                return {};

            const auto now = juce::Time::getMillisecondCounter();
            auto info = objOf ({ { "used", h->autoTurns }, { "max", GoalHints::maxAutoTurns }, { "gapSec", (int) (h->gapMs / 1000) },
                                 { "waitSec", h->lastAuto != 0 && now - h->lastAuto < h->gapMs ? juce::var ((int) ((h->gapMs - (now - h->lastAuto) + 999) / 1000)) : juce::var (0) } });

            if (h->autoTurn > 0)
            {
                int next = 0;
                const auto all = ctx.agent->eventsSince (0, next);

                if (auto* evs = all.getArray())
                    for (auto& e : *evs)
                        if (e.getProperty ("type", {}).toString() == "done" && (int) e.getProperty ("turn", 0) == h->autoTurn)
                            info.getDynamicObject()->setProperty ("last", objOf ({ { "turn", h->autoTurn }, { "durationMs", e.getProperty ("durationMs", {}) },
                                                                                   { "tokens", e.getProperty ("tokens", {}) } }));
            }

            return info;
        }
    }
}
