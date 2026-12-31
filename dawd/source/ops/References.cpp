#include "AnalysisSource.h"
#include "../Origins.h"

// Reference songs of a project (ARCHITECTURE.md, reference songs in the
// project; docs/producer-agent-concept.md, part 1): several songs to compare
// with, each with a name, the grid (Tempo) and the parts (Structure). They
// live in <project>/references.json, format "unidaw-references", version 1.
// Like the comments on the UI they are notes about the project, not the
// song: no version, no node action, no song undo (the UI offers Undo after a
// remove). The file stays where it is; its stems come from the stem cache of
// separateStems {file} (whole file, four stems) and are looked up on read.
// Marks (part 2 of the concept): time ranges of a reference or one of its
// stems with a note, ids m<N> counted by the same next as r<N>.
namespace dawd
{
    namespace
    {
        const int maxName = 60;
        const int maxParts = 200;
        const int maxMarks = 200;
        const int maxNote = 2000;
        const char* stemKinds[] = { "vocals", "bass", "drums", "other" };

        juce::var err (const juce::String& e)
        {
            return resultObj (false, { { "error", e } });
        }

        juce::File referencesFile (DawdContext& ctx)
        {
            return ctx.tree->projectDir.getChildFile ("references.json");
        }

        bool isNumber (const juce::var& v)
        {
            return v.isInt() || v.isInt64() || v.isDouble();
        }

        int idNumber (const juce::var& r)
        {
            auto id = r.getProperty ("id", {}).toString();
            return id.startsWithChar ('r') ? id.substring (1).getIntValue() : 0;
        }

        // The list in the file, in the order they were added
        juce::Array<juce::var> readReferences (DawdContext& ctx)
        {
            juce::Array<juce::var> out;
            auto json = juce::JSON::parse (referencesFile (ctx));

            if (auto* list = json.getProperty ("references", {}).getArray())
                for (auto& r : *list)
                    if (r.isObject() && idNumber (r) > 0 && r.getProperty ("file", {}).toString().isNotEmpty())
                        out.add (r);

            std::sort (out.begin(), out.end(), [] (const juce::var& a, const juce::var& b) { return idNumber (a) < idNumber (b); });
            return out;
        }

        int markNumber (const juce::var& m)
        {
            auto id = m.getProperty ("id", {}).toString();
            return id.startsWithChar ('m') ? id.substring (1).getIntValue() : 0;
        }

        // next counts the ids of references and their marks: never reused
        int nextId (DawdContext& ctx, const juce::Array<juce::var>& list)
        {
            int next = (int) juce::JSON::parse (referencesFile (ctx)).getProperty ("next", 1);

            for (auto& r : list)
            {
                next = juce::jmax (next, idNumber (r) + 1);

                if (auto* marks = r.getProperty ("marks", {}).getArray())
                    for (auto& m : *marks)
                        next = juce::jmax (next, markNumber (m) + 1);
            }

            return juce::jmax (1, next);
        }

        bool writeReferences (DawdContext& ctx, const juce::Array<juce::var>& list, int next)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("format", "unidaw-references");
            o->setProperty ("version", 1);
            o->setProperty ("next", next);
            o->setProperty ("references", list);

            auto f = referencesFile (ctx);
            juce::TemporaryFile tmp (f);

            return tmp.getFile().replaceWithText (juce::JSON::toString (juce::var (o)) + "\n")
                && tmp.overwriteTargetFileWithTemporary();
        }

        int indexOf (const juce::Array<juce::var>& list, const juce::String& key)
        {
            const auto k = key.trim();

            for (int i = 0; i < list.size(); ++i)
                if (list[i].getProperty ("id", {}).toString() == k)
                    return i;

            for (int i = 0; i < list.size(); ++i)
                if (list[i].getProperty ("name", {}).toString().equalsIgnoreCase (k))
                    return i;

            return -1;
        }

        juce::String unknown (const juce::var& key)
        {
            return "unknown reference: " + key.toString() + " (listReferences names them)";
        }

        bool nameTaken (const juce::Array<juce::var>& list, const juce::String& name, int except)
        {
            for (int i = 0; i < list.size(); ++i)
                if (i != except && list[i].getProperty ("name", {}).toString().equalsIgnoreCase (name))
                    return true;

            return false;
        }

        // The entry as the ops give it out: missing, stems (yes/no) and stemFiles
        juce::var view (DawdContext& ctx, const juce::var& r)
        {
            auto v = r.clone();
            auto* o = v.getDynamicObject();
            const juce::File file (r.getProperty ("file", {}).toString());
            auto* stems = new juce::DynamicObject();
            auto* files = new juce::DynamicObject();
            auto dir = wholeFileStemsDir (ctx, file);

            for (auto s : stemKinds)
            {
                auto f = dir.getChildFile (juce::String (s) + ".wav");
                stems->setProperty (s, f.existsAsFile());

                if (f.existsAsFile())
                    files->setProperty (s, f.getFullPathName());
            }

            if (! o->getProperty ("marks").isArray())
                o->setProperty ("marks", juce::Array<juce::var>());

            o->setProperty ("missing", ! file.existsAsFile());
            o->setProperty ("stems", juce::var (stems));
            o->setProperty ("stemFiles", juce::var (files));
            return v;
        }

        juce::var views (DawdContext& ctx, const juce::Array<juce::var>& list)
        {
            juce::Array<juce::var> out;

            for (auto& r : list)
                out.add (view (ctx, r));

            return out;
        }

        juce::String checkName (const juce::var& v, juce::String& name)
        {
            name = v.toString().trim();

            if (! v.isString() || name.isEmpty())
                return "the name is empty: give the reference a name";

            if (name.length() > maxName || name.containsChar ('\n'))
                return "the name is too long: one line, at most " + juce::String (maxName) + " characters";

            return {};
        }

        double round3 (double v) { return std::round (v * 1000.0) / 1000.0; }

        // grid {bpm, firstDownbeat?, beatsPerBar?}; null = no grid
        juce::String checkGrid (const juce::var& g, juce::var& out)
        {
            if (g.isVoid())
            {
                out = juce::var();
                return {};
            }

            const juce::String how = "grid needs {bpm: 30..300, firstDownbeat: seconds >= 0, beatsPerBar: 1..16} or null";

            if (! g.isObject() || ! isNumber (g.getProperty ("bpm", {})))
                return how;

            const double bpm = g.getProperty ("bpm", 0.0);
            const auto fd = g.getProperty ("firstDownbeat", 0.0);
            const auto bpb = g.getProperty ("beatsPerBar", 4);

            if (bpm < 30.0 || bpm > 300.0 || ! isNumber (fd) || (double) fd < 0.0 || ! isNumber (bpb) || (int) bpb < 1 || (int) bpb > 16)
                return how;

            auto* o = new juce::DynamicObject();
            o->setProperty ("bpm", round3 (bpm));
            o->setProperty ("firstDownbeat", round3 ((double) fd));
            o->setProperty ("beatsPerBar", (int) bpb);
            out = juce::var (o);
            return {};
        }

        // parts [{start, end, label}] in seconds of the file
        juce::String checkParts (const juce::var& p, juce::var& out)
        {
            auto* a = p.getArray();

            if (p.isVoid())
            {
                out = juce::Array<juce::var>();
                return {};
            }

            if (a == nullptr || a->size() > maxParts)
                return "parts must be a list of at most " + juce::String (maxParts) + " {start, end, label} in seconds of the file";

            juce::Array<juce::var> list;

            for (auto& x : *a)
            {
                const auto s = x.getProperty ("start", {}), e = x.getProperty ("end", {});
                auto label = x.getProperty ("label", {}).toString().trim();

                if (! isNumber (s) || ! isNumber (e) || (double) s < 0.0 || (double) e <= (double) s)
                    return "each part needs 0 <= start < end (seconds of the file)";

                if (label.isEmpty() || label.length() > maxName || label.containsChar ('\n'))
                    return "each part needs a label: one line, at most " + juce::String (maxName) + " characters";

                auto* o = new juce::DynamicObject();
                o->setProperty ("start", round3 ((double) s));
                o->setProperty ("end", round3 ((double) e));
                o->setProperty ("label", label);
                list.add (juce::var (o));
            }

            out = list;
            return {};
        }

        // Applies name/grid/parts of cmd to the entry o; error text or ""
        juce::String applyFields (const juce::Array<juce::var>& list, int self, const juce::var& cmd, juce::DynamicObject& o)
        {
            if (cmd.hasProperty ("name"))
            {
                juce::String name;

                if (auto e = checkName (cmd.getProperty ("name", {}), name); e.isNotEmpty())
                    return e;

                if (nameTaken (list, name, self))
                    return "the name \"" + name + "\" is taken: each reference of the project has its own name";

                o.setProperty ("name", name);
            }

            if (cmd.hasProperty ("grid"))
            {
                juce::var g;

                if (auto e = checkGrid (cmd.getProperty ("grid", {}), g); e.isNotEmpty())
                    return e;

                if (g.isVoid())
                    o.removeProperty ("grid");
                else
                    o.setProperty ("grid", g);
            }

            if (cmd.hasProperty ("parts"))
            {
                juce::var p;

                if (auto e = checkParts (cmd.getProperty ("parts", {}), p); e.isNotEmpty())
                    return e;

                o.setProperty ("parts", p);
            }

            return {};
        }

        // Length of an audio file in seconds, -1 when it cannot be read
        double fileSeconds (DawdContext& ctx, const juce::File& file)
        {
            std::unique_ptr<juce::AudioFormatReader> reader (ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (file));
            return reader != nullptr && reader->sampleRate > 0 ? (double) reader->lengthInSamples / reader->sampleRate : -1.0;
        }

        // source/start/end/note of cmd into the mark m (only what cmd has);
        // seconds = length of the reference file (-1: unknown). Error text or ""
        juce::String applyMark (const juce::var& cmd, double seconds, juce::DynamicObject& m)
        {
            if (cmd.hasProperty ("source"))
            {
                auto source = cmd.getProperty ("source", {}).toString().trim().toLowerCase();

                if (source != "mix" && ! juce::StringArray (stemKinds, 4).contains (source))
                    return "unknown source: " + source + " (mix, vocals, bass, drums or other)";

                m.setProperty ("source", source);
            }

            for (auto key : { "start", "end" })
                if (cmd.hasProperty (key))
                {
                    const auto v = cmd.getProperty (key, {});

                    if (! isNumber (v) || (double) v < 0.0)
                        return juce::String (key) + " must be seconds of the file (a number >= 0)";

                    m.setProperty (key, round3 ((double) v));
                }

            const double start = m.getProperty ("start");
            double end = m.getProperty ("end");

            if (end <= start)
                return "the mark needs start < end (seconds of the file)";

            if (seconds > 0.0 && start >= seconds)
                return "the mark starts behind the end of the file (" + juce::String (seconds, 2) + " s)";

            if (seconds > 0.0 && end > seconds + 0.05)
                return "the mark ends behind the end of the file (" + juce::String (seconds, 2) + " s)";

            // Up to 50 ms behind the end (rounded length): the end of the file
            if (seconds > 0.0 && end > seconds)
            {
                end = std::floor (seconds * 1000.0) / 1000.0;
                m.setProperty ("end", end);

                if (end <= start)
                    return "the mark needs start < end (seconds of the file)";
            }

            if (cmd.hasProperty ("note"))
            {
                const auto v = cmd.getProperty ("note", {});

                if (! v.isString())
                    return "note must be text";

                const auto note = v.toString().trim();

                if (note.length() > maxNote)
                    return "the note is too long: at most " + juce::String (maxNote) + " characters";

                m.setProperty ("note", note);
            }

            return {};
        }

        // Where a mark is: index of its reference and of the mark, or -1
        std::pair<int, int> findMark (const juce::Array<juce::var>& list, const juce::String& id)
        {
            const auto k = id.trim();

            for (int i = 0; i < list.size(); ++i)
                if (auto* marks = list[i].getProperty ("marks", {}).getArray())
                    for (int j = 0; j < marks->size(); ++j)
                        if (marks->getReference (j).getProperty ("id", {}).toString() == k)
                            return { i, j };

            return { -1, -1 };
        }

        juce::String unknownMark (const juce::var& id)
        {
            return "unknown mark: " + id.toString() + " (listReferences names the marks of each reference)";
        }

        // The marks of a reference sorted by start (then id)
        void sortMarks (juce::Array<juce::var>& marks)
        {
            std::sort (marks.begin(), marks.end(), [] (const juce::var& a, const juce::var& b)
            {
                const double sa = a.getProperty ("start", 0.0), sb = b.getProperty ("start", 0.0);
                return sa != sb ? sa < sb : markNumber (a) < markNumber (b);
            });
        }

        // The id of a removed reference (prefix r) or mark (m) to bring back:
        // one this project has given out (below next). Whether it is free is
        // up to the caller. Error text or ""
        juce::String removedId (const juce::var& v, const juce::String& prefix, int next, juce::String& id)
        {
            id = v.toString().trim();
            const int n = id.startsWith (prefix) ? id.substring (1).getIntValue() : 0;

            if (n < 1 || n >= next || id != prefix + juce::String (n))
                return "id brings back a removed " + juce::String (prefix == "r" ? "reference" : "mark") + ": " + id
                     + " was never one of this project (leave id out for a new one)";

            return {};
        }

        // A mark from {source?, start, end, note?} with the given id, or the
        // next one when id is empty
        juce::String newMark (const juce::var& spec, double seconds, const juce::String& id, int& next, juce::var& out)
        {
            if (! spec.isObject() || ! spec.hasProperty ("start") || ! spec.hasProperty ("end"))
                return "a new mark needs start and end (seconds of the file)";

            juce::var m (new juce::DynamicObject());
            auto* o = m.getDynamicObject();
            o->setProperty ("source", "mix");
            o->setProperty ("note", "");

            if (auto e = applyMark (spec, seconds, *o); e.isNotEmpty())
                return e;

            juce::var props (new juce::DynamicObject());   // fixed order in the file: id, source, start, end, note, created
            auto* p = props.getDynamicObject();
            p->setProperty ("id", id.isNotEmpty() ? id : "m" + juce::String (next++));

            for (auto k : { "source", "start", "end", "note" })
                p->setProperty (k, o->getProperty (k));

            p->setProperty ("created", juce::Time::getCurrentTime().toISO8601 (true));
            out = props;
            return {};
        }

        juce::var listReply (DawdContext& ctx, const juce::Array<juce::var>& list, std::initializer_list<std::pair<juce::Identifier, juce::var>> extra = {})
        {
            auto r = resultObj (true, extra);
            r.getDynamicObject()->setProperty ("references", views (ctx, list));
            return r;
        }
    }

    // A reference of the open project by id or name: the entry with
    // stemFiles, or void and an error text
    juce::var findReference (DawdContext& ctx, const juce::var& key, juce::String& error)
    {
        if (! ctx.tree)
        {
            error = "references belong to a project: open one, or pass file";
            return {};
        }

        auto list = readReferences (ctx);
        const int at = indexOf (list, key.toString());

        if (at < 0)
        {
            error = unknown (key);
            return {};
        }

        return view (ctx, list[at]);
    }

    juce::var opListReferences (DawdContext& ctx, const juce::var&)
    {
        return listReply (ctx, readReferences (ctx));
    }

    namespace
    {
        // Mix of another unidaw project as a reference (global search, "Use as
        // reference"): the current node of its song tree as saved, rendered
        // like bounceNode without opening it — the open project stays as it
        // is. The file goes to <this project>/references/<id>/<folder name>.wav
        // (id from the path: two projects with the same folder name get two
        // files); a second add renders it again and finds the same reference.
        // Error text or "".
        juce::String renderProjectMix (DawdContext& ctx, const juce::String& project, juce::File& out)
        {
            if (! juce::File::isAbsolutePath (project))
                return "fromProject must be the absolute path of the project folder: " + project;

            const juce::File dir (project);
            TreeState t;

            if (! TreeState::load (t, dir))
                return "no unidaw project in " + dir.getFullPathName() + " (no song tree)";

            if (dir == ctx.tree->projectDir)
                return "that is the open project: pick another one";

            if (isRecording (ctx))
                return "recording in progress";

            auto* node = t.find (t.current);
            auto editFile = node != nullptr ? dir.getChildFile (node->file) : juce::File();

            if (! editFile.existsAsFile())
                return "edit file of " + dir.getFileName() + " missing: " + editFile.getFullPathName();

            auto edit = loadEditForRender (ctx, editFile);

            if (edit == nullptr)
                return "cannot load " + dir.getFileName();

            out = ctx.tree->projectDir.getChildFile ("references")
                      .getChildFile (juce::String::toHexString (dir.getFullPathName().hashCode64()))
                      .getChildFile (juce::File::createLegalFileName (dir.getFileName()) + ".wav");
            out.getParentDirectory().createDirectory();

            auto opts = new juce::DynamicObject();
            opts->setProperty ("format", "wav");
            opts->setProperty ("bitDepth", 24);
            ctx.load.setPhase ("render " + dir.getFileName());
            auto rendered = renderEditMix (ctx, *edit, juce::var (opts), out);

            if (! (bool) rendered.getProperty ("ok", false))
                return dir.getFileName() + ": " + rendered.getProperty ("error", "render failed").toString();

            // Licence block: the mix comes from all material of the project
            recordOrigins (out, soundingOrigins (*edit, 0.0, 1.0e9, -1));
            return {};
        }
    }

    static juce::var addReferenceFile (DawdContext& ctx, const juce::var& cmd);

    // addReference {file | fromProject, name?, grid?, parts?, marks?} — not
    // "project": that key runs a command in another open project (runInProject)
    juce::var opAddReference (DawdContext& ctx, const juce::var& cmd)
    {
        if (! cmd.hasProperty ("fromProject"))
            return addReferenceFile (ctx, cmd);

        if (cmd.hasProperty ("file"))
            return err ("file or fromProject, not both");

        juce::File out;
        const auto from = cmd.getProperty ("fromProject", {}).toString().trim();

        if (auto e = renderProjectMix (ctx, from, out); e.isNotEmpty())
            return err (e);

        auto withFile = cmd.clone();
        withFile.getDynamicObject()->removeProperty ("fromProject");
        withFile.getDynamicObject()->setProperty ("file", out.getFullPathName());
        auto res = addReferenceFile (ctx, withFile);

        if (auto* o = res.getDynamicObject(); (bool) res.getProperty ("ok", false))
            o->setProperty ("fromProject", from);

        return res;
    }

    // addReference {file, name?, grid?, parts?, id?, marks?}: the same file
    // again gives the entry it already has (existing: true) — the UI adds what
    // it plays. id (also in marks) brings a removed one back under its old id
    // (Undo in the UI), so song goals that name it measure again
    static juce::var addReferenceFile (DawdContext& ctx, const juce::var& cmd)
    {
        auto path = cmd.getProperty ("file", {}).toString().trim();

        if (path.isEmpty())
            return err ("no file: the path of the song (wav, flac, ogg, mp3)");

        if (! juce::File::isAbsolutePath (path))
            return err ("file must be an absolute path: " + path);

        const juce::File file (path);

        if (! file.existsAsFile())
            return err ("no such file: " + path);

        {
            std::unique_ptr<juce::AudioFormatReader> reader (ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (file));

            if (reader == nullptr)
                return err ("cannot read audio file: " + file.getFileName());
        }

        auto list = readReferences (ctx);

        for (int i = 0; i < list.size(); ++i)
            if (juce::File (list[i].getProperty ("file", {}).toString()) == file)
                return listReply (ctx, list, { { "reference", view (ctx, list[i]) }, { "existing", true } });

        juce::var r (new juce::DynamicObject());
        auto* o = r.getDynamicObject();
        int next = nextId (ctx, list);

        // Name: given, else the file name (unique with " 2", " 3" …)
        if (! cmd.hasProperty ("name"))
        {
            auto base = file.getFileNameWithoutExtension().trim().substring (0, maxName - 3).trim();
            auto name = base.isEmpty() ? juce::String ("Reference") : base;

            for (int n = 2; nameTaken (list, name, -1); ++n)
                name = base + " " + juce::String (n);

            o->setProperty ("name", name);
        }

        if (auto e = applyFields (list, -1, cmd, *o); e.isNotEmpty())
            return err (e);

        juce::String id;

        if (cmd.hasProperty ("id"))
        {
            if (auto e = removedId (cmd.getProperty ("id", {}), "r", next, id); e.isNotEmpty())
                return err (e);

            for (auto& x : list)
                if (x.getProperty ("id", {}).toString() == id)
                    return err ("reference " + id + " is still there: \"" + x.getProperty ("name", {}).toString() + "\"");
        }

        const int given = next;   // ids below were given out before this command

        if (id.isEmpty())
            id = "r" + juce::String (next++);

        // marks [{source?, start, end, note?, id?}]
        juce::Array<juce::var> marks;

        if (cmd.hasProperty ("marks"))
        {
            auto* a = cmd.getProperty ("marks", {}).getArray();

            if (a == nullptr || a->size() > maxMarks)
                return err ("marks must be a list of at most " + juce::String (maxMarks) + " {source?, start, end, note?}");

            const double seconds = fileSeconds (ctx, file);

            for (auto& x : *a)
            {
                juce::var m;
                juce::String markId;

                if (x.hasProperty ("id"))
                {
                    if (auto e = removedId (x.getProperty ("id", {}), "m", given, markId); e.isNotEmpty())
                        return err ("marks: " + e);

                    bool taken = findMark (list, markId).first >= 0;

                    for (auto& other : marks)
                        taken = taken || other.getProperty ("id", {}).toString() == markId;

                    if (taken)
                        return err ("marks: mark " + markId + " is still there");
                }

                if (auto e = newMark (x, seconds, markId, next, m); e.isNotEmpty())
                    return err ("marks: " + e);

                marks.add (m);
            }

            sortMarks (marks);
        }

        juce::var props (new juce::DynamicObject());   // fixed order in the file: id, name, file, added, grid, parts
        auto* p = props.getDynamicObject();
        p->setProperty ("id", id);
        p->setProperty ("name", o->getProperty ("name"));
        p->setProperty ("file", file.getFullPathName());
        p->setProperty ("added", juce::Time::getCurrentTime().toISO8601 (true));

        if (o->hasProperty ("grid"))
            p->setProperty ("grid", o->getProperty ("grid"));

        p->setProperty ("parts", o->hasProperty ("parts") ? o->getProperty ("parts") : juce::var (juce::Array<juce::var>()));
        p->setProperty ("marks", marks);
        list.add (props);
        std::sort (list.begin(), list.end(), [] (const juce::var& a, const juce::var& b) { return idNumber (a) < idNumber (b); });

        if (! writeReferences (ctx, list, next))
            return err ("cannot write " + referencesFile (ctx).getFullPathName());

        return listReply (ctx, list, { { "reference", view (ctx, props) }, { "existing", false } });
    }

    // updateReference {reference, name?, grid?, parts?}
    juce::var opUpdateReference (DawdContext& ctx, const juce::var& cmd)
    {
        if (! cmd.hasProperty ("reference"))
            return err ("no reference: its id or name (listReferences names them)");

        auto list = readReferences (ctx);
        const int at = indexOf (list, cmd.getProperty ("reference", {}).toString());

        if (at < 0)
            return err (unknown (cmd.getProperty ("reference", {})));

        if (! cmd.hasProperty ("name") && ! cmd.hasProperty ("grid") && ! cmd.hasProperty ("parts"))
            return err ("nothing to change: name, grid or parts");

        auto r = list[at].clone();

        if (auto e = applyFields (list, at, cmd, *r.getDynamicObject()); e.isNotEmpty())
            return err (e);

        list.set (at, r);

        if (! writeReferences (ctx, list, nextId (ctx, list)))
            return err ("cannot write " + referencesFile (ctx).getFullPathName());

        return listReply (ctx, list, { { "reference", view (ctx, r) } });
    }

    // removeReference {reference}: the entry goes, the file and its stems stay
    juce::var opRemoveReference (DawdContext& ctx, const juce::var& cmd)
    {
        if (! cmd.hasProperty ("reference"))
            return err ("no reference: its id or name (listReferences names them)");

        auto list = readReferences (ctx);
        const int at = indexOf (list, cmd.getProperty ("reference", {}).toString());

        if (at < 0)
            return err (unknown (cmd.getProperty ("reference", {})));

        auto gone = view (ctx, list[at]);
        const int next = nextId (ctx, list);
        list.remove (at);

        if (! writeReferences (ctx, list, next))
            return err ("cannot write " + referencesFile (ctx).getFullPathName());

        return listReply (ctx, list, { { "reference", gone } });
    }

    // A mark of the open project's references by id: the reference entry (as
    // findReference gives it) and the mark, or void and an error text
    juce::var findReferenceMark (DawdContext& ctx, const juce::String& id, juce::var& mark, juce::String& error)
    {
        if (! ctx.tree)
        {
            error = "references belong to a project: open one, or pass file";
            return {};
        }

        auto list = readReferences (ctx);
        auto [at, j] = findMark (list, id);

        if (at < 0)
        {
            error = unknownMark (id);
            return {};
        }

        mark = list[at].getProperty ("marks", {})[j];
        return view (ctx, list[at]);
    }

    // setReferenceMark {reference, source?, start, end, note?} adds a mark;
    // {id, source?, start?, end?, note?} changes one; {id, reference, start,
    // end, …} with the id of a deleted mark brings it back (Undo in the UI)
    juce::var opSetReferenceMark (DawdContext& ctx, const juce::var& cmd)
    {
        auto list = readReferences (ctx);
        int next = nextId (ctx, list);
        int at = -1;
        juce::var mark;
        juce::String back;   // id of a deleted mark to bring back

        if (cmd.hasProperty ("id") && cmd.hasProperty ("reference") && cmd.hasProperty ("start") && cmd.hasProperty ("end")
            && findMark (list, cmd.getProperty ("id", {}).toString()).first < 0)
            if (auto e = removedId (cmd.getProperty ("id", {}), "m", next, back); e.isNotEmpty())
                return err (e);

        if (cmd.hasProperty ("id") && back.isEmpty())
        {
            auto [i, j] = findMark (list, cmd.getProperty ("id", {}).toString());

            if (i < 0)
                return err (unknownMark (cmd.getProperty ("id", {})));

            if (cmd.hasProperty ("reference") && indexOf (list, cmd.getProperty ("reference", {}).toString()) != i)
                return err ("mark " + cmd.getProperty ("id", {}).toString() + " belongs to reference \"" + list[i].getProperty ("name", {}).toString()
                            + "\": a mark stays with its reference");

            if (! cmd.hasProperty ("source") && ! cmd.hasProperty ("start") && ! cmd.hasProperty ("end") && ! cmd.hasProperty ("note"))
                return err ("nothing to change: source, start, end or note");

            at = i;
            mark = list[i].getProperty ("marks", {})[j].clone();

            if (auto e = applyMark (cmd, fileSeconds (ctx, juce::File (list[i].getProperty ("file", {}).toString())), *mark.getDynamicObject()); e.isNotEmpty())
                return err (e);

            auto marks = *list[i].getProperty ("marks", {}).getArray();
            marks.set (j, mark);
            sortMarks (marks);
            auto r = list[i].clone();
            r.getDynamicObject()->setProperty ("marks", marks);
            list.set (i, r);
        }
        else
        {
            if (! cmd.hasProperty ("reference"))
                return err ("no reference: its id or name (listReferences names them), or id to change a mark");

            at = indexOf (list, cmd.getProperty ("reference", {}).toString());

            if (at < 0)
                return err (unknown (cmd.getProperty ("reference", {})));

            juce::Array<juce::var> marks;

            if (auto* a = list[at].getProperty ("marks", {}).getArray())
                marks = *a;

            if (marks.size() >= maxMarks)
                return err ("reference \"" + list[at].getProperty ("name", {}).toString() + "\" has " + juce::String (maxMarks) + " marks: delete one first");

            if (auto e = newMark (cmd, fileSeconds (ctx, juce::File (list[at].getProperty ("file", {}).toString())), back, next, mark); e.isNotEmpty())
                return err (e);

            marks.add (mark);
            sortMarks (marks);
            auto r = list[at].clone();
            r.getDynamicObject()->setProperty ("marks", marks);
            list.set (at, r);
        }

        if (! writeReferences (ctx, list, next))
            return err ("cannot write " + referencesFile (ctx).getFullPathName());

        return listReply (ctx, list, { { "reference", view (ctx, list[at]) }, { "mark", mark } });
    }

    // deleteReferenceMark {id}: the reply names the mark and its reference
    // (the UI's Undo brings it back with its id)
    juce::var opDeleteReferenceMark (DawdContext& ctx, const juce::var& cmd)
    {
        if (! cmd.hasProperty ("id"))
            return err ("no id: the mark's id (listReferences names the marks of each reference)");

        auto list = readReferences (ctx);
        auto [i, j] = findMark (list, cmd.getProperty ("id", {}).toString());

        if (i < 0)
            return err (unknownMark (cmd.getProperty ("id", {})));

        const int next = nextId (ctx, list);
        auto marks = *list[i].getProperty ("marks", {}).getArray();
        auto gone = marks[j];
        marks.remove (j);
        auto r = list[i].clone();
        r.getDynamicObject()->setProperty ("marks", marks);
        list.set (i, r);

        if (! writeReferences (ctx, list, next))
            return err ("cannot write " + referencesFile (ctx).getFullPathName());

        return listReply (ctx, list, { { "reference", view (ctx, r) }, { "mark", gone } });
    }
}
