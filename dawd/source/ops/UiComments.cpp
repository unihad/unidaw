#include "Ops.h"
#include <atomic>
#include <limits>

// Comments on the Flow UI (ARCHITECTURE.md, comments on the UI): a user
// marks a component of the layout (or a spot in it) and writes a comment —
// "a zoom is missing here". The address is the component id of the layout
// model (COMPONENTS in flow.html, docs/ui-konzept-v0-3.md), optional the
// spot as fractions x/y (0…1) of the component — never a DOM path. The
// comments belong to the project: <project>/ui-comments.json, format
// "unidaw-ui-comments", version 1. Like the views they are notes about the
// workplace, not the song: no version, no node action, no song undo (the UI
// offers Undo after a delete in the status line).
namespace dawd
{
    namespace
    {
        const int maxText = 2000;

        // Counts changes of any project, so every open window of the UI
        // follows a change by the agent or another window (position.uiCommentSeq)
        std::atomic<uint32_t> changeSeq { 0 };

        juce::var err (const juce::String& e)
        {
            return resultObj (false, { { "error", e } });
        }

        juce::File commentsFile (DawdContext& ctx)
        {
            return ctx.tree->projectDir.getChildFile ("ui-comments.json");
        }

        // Same ids in the same order as COMPONENTS in flow.html (ui_comments_flow
        // compares them)
        const juce::StringArray components {
            "tree", "timeline", "monitor", "input", "routing", "mixer", "notes", "audioed",
            "recipes", "agent", "video", "spectrum3d", "harmony", "reference", "goal", "decisions",
            "analysis", "spectrum", "goniometer", "loudness"
        };

        juce::String unknownComponent (const juce::String& c)
        {
            return "unknown component: \"" + c + "\" (the panels of the layout: " + components.joinIntoString (", ") + ")";
        }

        // The list in the file, sorted by id (= the order they were made in)
        juce::Array<juce::var> readComments (DawdContext& ctx)
        {
            juce::Array<juce::var> out;
            auto json = juce::JSON::parse (commentsFile (ctx));

            if (auto* list = json.getProperty ("comments", {}).getArray())
                for (auto& c : *list)
                    if (c.isObject() && (int) c.getProperty ("id", 0) > 0)
                        out.add (c);

            std::sort (out.begin(), out.end(), [] (const juce::var& a, const juce::var& b) {
                return (int) a.getProperty ("id", 0) < (int) b.getProperty ("id", 0);
            });

            return out;
        }

        bool writeComments (DawdContext& ctx, const juce::Array<juce::var>& list, int next)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("format", "unidaw-ui-comments");
            o->setProperty ("version", 1);
            o->setProperty ("next", next);
            o->setProperty ("comments", list);

            auto f = commentsFile (ctx);
            juce::TemporaryFile tmp (f);

            if (! tmp.getFile().replaceWithText (juce::JSON::toString (juce::var (o)) + "\n")
                || ! tmp.overwriteTargetFileWithTemporary())
                return false;

            ++changeSeq;
            return true;
        }

        int nextId (DawdContext& ctx, const juce::Array<juce::var>& list)
        {
            int next = (int) juce::JSON::parse (commentsFile (ctx)).getProperty ("next", 1);

            for (auto& c : list)
                next = juce::jmax (next, (int) c.getProperty ("id", 0) + 1);

            return juce::jmax (1, next);
        }

        // Number in the list: 1, 2, 3 … in the order of the ids
        juce::var numbered (const juce::Array<juce::var>& list)
        {
            juce::Array<juce::var> out;

            for (int i = 0; i < list.size(); ++i)
            {
                auto c = list[i].clone();
                c.getDynamicObject()->setProperty ("number", i + 1);
                out.add (c);
            }

            return out;
        }

        int indexOf (const juce::Array<juce::var>& list, int id)
        {
            for (int i = 0; i < list.size(); ++i)
                if ((int) list[i].getProperty ("id", 0) == id)
                    return i;

            return -1;
        }

        juce::String now()
        {
            return juce::Time::getCurrentTime().toISO8601 (true);
        }
    }

    uint32_t uiCommentSeq()
    {
        return changeSeq.load();
    }

    juce::var opListUiComments (DawdContext& ctx, const juce::var&)
    {
        return resultObj (true, { { "comments", numbered (readComments (ctx)) }, { "seq", (juce::int64) uiCommentSeq() } });
    }

    // setUiComment {component, x?, y?, text} = a new comment; {id, text?,
    // component?, x?, y?} changes one
    juce::var opSetUiComment (DawdContext& ctx, const juce::var& cmd)
    {
        auto list = readComments (ctx);
        const bool create = ! cmd.hasProperty ("id");
        const int id = (int) cmd.getProperty ("id", 0);
        const int at = create ? -1 : indexOf (list, id);

        if (! create && at < 0)
            return err ("unknown comment: " + cmd.getProperty ("id", {}).toString() + " (listUiComments names them)");

        juce::var c = create ? juce::var (new juce::DynamicObject()) : list[at].clone();
        auto* o = c.getDynamicObject();

        if (create || cmd.hasProperty ("component"))
        {
            auto comp = cmd.getProperty ("component", {}).toString();

            if (comp.isEmpty())
                return err ("no component: the id of a panel of the layout (timeline, mixer, routing ...)");

            if (! components.contains (comp))
                return err (unknownComponent (comp));

            o->setProperty ("component", comp);
        }

        // The spot in the component: both or none, fractions of its size
        if (cmd.hasProperty ("x") != cmd.hasProperty ("y"))
            return err ("x and y go together: the spot in the component (0 to 1 of its width and height)");

        if (cmd.hasProperty ("x"))
        {
            auto x = cmd.getProperty ("x", {}), y = cmd.getProperty ("y", {});

            if (x.isVoid() && y.isVoid())   // null = the whole component
            {
                o->removeProperty ("x");
                o->removeProperty ("y");
            }
            else
            {
                const bool num = (x.isDouble() || x.isInt() || x.isInt64()) && (y.isDouble() || y.isInt() || y.isInt64());

                if (! num || (double) x < 0 || (double) x > 1 || (double) y < 0 || (double) y > 1)
                    return err ("x and y must be numbers from 0 to 1 (the spot in the component)");

                o->setProperty ("x", std::round ((double) x * 10000.0) / 10000.0);
                o->setProperty ("y", std::round ((double) y * 10000.0) / 10000.0);
            }
        }

        if (create || cmd.hasProperty ("text"))
        {
            auto text = cmd.getProperty ("text", {}).toString().trim();

            if (text.isEmpty())
                return err ("the comment is empty: write what you noticed");

            if (text.length() > maxText)
                return err ("the comment is too long: at most " + juce::String (maxText) + " characters");

            o->setProperty ("text", text);
        }

        int next = nextId (ctx, list);

        if (create)
        {
            o->setProperty ("id", next++);
            o->setProperty ("created", now());
            list.add (c);
        }
        else
        {
            o->setProperty ("updated", now());
            list.set (at, c);
        }

        if (! writeComments (ctx, list, next))
            return err ("cannot write " + commentsFile (ctx).getFullPathName());

        auto all = numbered (list);
        auto mine = all[create ? list.size() - 1 : at];

        return resultObj (true, { { "comment", mine }, { "created", create }, { "comments", all },
                                  { "seq", (juce::int64) uiCommentSeq() } });
    }

    juce::var opDeleteUiComment (DawdContext& ctx, const juce::var& cmd)
    {
        if (! cmd.hasProperty ("id"))
            return err ("no id (listUiComments names them)");

        auto list = readComments (ctx);
        const int at = indexOf (list, (int) cmd.getProperty ("id", 0));

        if (at < 0)
            return err ("unknown comment: " + cmd.getProperty ("id", {}).toString() + " (listUiComments names them)");

        auto gone = numbered (list)[at];
        const int next = nextId (ctx, list);
        list.remove (at);

        if (! writeComments (ctx, list, next))
            return err ("cannot write " + commentsFile (ctx).getFullPathName());

        return resultObj (true, { { "comment", gone }, { "comments", numbered (list) }, { "seq", (juce::int64) uiCommentSeq() } });
    }

    // ── Comments to the agent, todos from the agent ─────────────────────
    // sendUiComments passes comments to the agent of the chat (agentSend),
    // the agent writes one todo per issue with writeUiTodo: a Markdown file
    // in the todo folder (uiTodoSettings; default <project>/todos). Format of
    // the files: ARCHITECTURE.md, todos from comments on the UI.
    namespace
    {
        const char* defaultTodoFolder = "todos";

        juce::File todoSettingsFile (DawdContext& ctx)
        {
            return ctx.configDir.getChildFile ("ui-todos.json");
        }

        // The folder as set: "" = default (todos in the project)
        juce::String todoFolderSetting (DawdContext& ctx)
        {
            return juce::JSON::parse (todoSettingsFile (ctx)).getProperty ("folder", {}).toString().trim();
        }

        // The folder on disk: absolute, ~/…, or relative to the project
        juce::File todoFolder (DawdContext& ctx)
        {
            auto f = todoFolderSetting (ctx);
            if (f.isEmpty())
                f = defaultTodoFolder;

            if (f.startsWith ("~/") || f == "~")
                return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (f.substring (2));

            if (juce::File::isAbsolutePath (f))
                return juce::File (f);

            return ctx.tree.has_value() ? ctx.tree->projectDir.getChildFile (f) : juce::File();
        }

        juce::var todoSettingsReply (DawdContext& ctx)
        {
            auto set = todoFolderSetting (ctx);
            auto dir = todoFolder (ctx);
            auto r = resultObj (true, { { "folder", set.isEmpty() ? juce::String (defaultTodoFolder) : set },
                                        { "default", set.isEmpty() } });
            if (dir != juce::File())
                r.getDynamicObject()->setProperty ("path", dir.getFullPathName());
            else
                r.getDynamicObject()->setProperty ("note", "a relative folder lies in the project: open a song to see its path");
            return r;
        }

        bool isNumber (const juce::var& v)
        {
            return v.isInt() || v.isInt64() || v.isDouble();
        }

        // The comments named by ids (a list of numbers); error text or empty
        juce::String commentsByIds (const juce::Array<juce::var>& list, const juce::var& ids, juce::Array<int>& at)
        {
            auto* a = ids.getArray();

            if (a == nullptr)
                return "comments must be a list of comment ids (listUiComments names them)";

            for (auto& id : *a)
            {
                const int i = isNumber (id) ? indexOf (list, (int) id) : -1;

                if (i < 0)
                    return "unknown comment: " + id.toString() + " (listUiComments names them)";

                at.addIfNotAlreadyThere (i);
            }

            return {};
        }

        // File name from the title: date-words.md, a-z 0-9 and -
        juce::String todoSlug (const juce::String& title)
        {
            juce::String s;

            for (auto c : title.toLowerCase())
                s << (((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) ? juce::String::charToString (c) : juce::String ("-"));

            while (s.contains ("--"))
                s = s.replace ("--", "-");

            s = s.substring (0, 60).trimCharactersAtStart ("-").trimCharactersAtEnd ("-");
            return s.isEmpty() ? juce::String ("todo") : s;
        }

        juce::String yamlQuoted (const juce::String& s)
        {
            return "\"" + s.replace ("\\", "\\\\").replace ("\"", "\\\"") + "\"";
        }

        const char* todoSource = "unidaw-ui-comments";

        // The fields of writeUiTodo/updateUiTodo; create: title, description
        // and done are required. Error text or empty.
        juce::String checkTodoFields (const juce::var& cmd, bool create)
        {
            auto title = cmd.getProperty ("title", {}).toString().trim();
            auto description = cmd.getProperty ("description", {}).toString().trim();
            auto done = cmd.getProperty ("done", {}).toString().trim();
            auto comp = cmd.getProperty ("component", {}).toString().trim();

            if ((create || cmd.hasProperty ("title")) && title.isEmpty())
                return "title missing: a short name of the todo";

            if (title.length() > 120 || title.containsChar ('\n'))
                return "title too long: one line, at most 120 characters";

            if ((create || cmd.hasProperty ("description")) && description.isEmpty())
                return "description missing: what the user noticed and what to change";

            if ((create || cmd.hasProperty ("done")) && done.isEmpty())
                return "done missing: when the todo is finished (one checkable sentence)";

            if (description.length() > 10000 || done.length() > 2000)
                return "too long: description at most 10000, done at most 2000 characters";

            if (comp.isNotEmpty() && ! components.contains (comp))
                return unknownComponent (comp);

            return {};
        }

        // A todo file split into its front matter (lines between the two
        // "---") and the body after it. ok = it has front matter.
        struct TodoFile
        {
            bool ok = false;
            juce::StringArray front;
            juce::String body;

            explicit TodoFile (const juce::File& f)
            {
                auto text = f.loadFileAsString().replace ("\r\n", "\n");

                if (! text.startsWith ("---\n"))
                    return;

                const int end = text.indexOf (3, "\n---\n");

                if (end < 0)
                    return;

                front.addLines (text.substring (4, end));
                body = text.substring (end + 5);
                ok = true;
            }

            int line (const juce::String& key) const
            {
                for (int i = 0; i < front.size(); ++i)
                    if (front[i].startsWith (key + ":"))
                        return i;
                return -1;
            }

            juce::String get (const juce::String& key) const
            {
                const int i = line (key);

                if (i < 0)
                    return {};

                auto v = front[i].fromFirstOccurrenceOf (":", false, false).trim();

                if (v.length() >= 2 && v.startsWithChar ('"') && v.endsWithChar ('"'))
                {
                    juce::String out;
                    for (int k = 1; k < v.length() - 1; ++k)
                    {
                        if (v[k] == '\\' && k + 1 < v.length() - 1)
                            ++k;
                        out << juce::String::charToString (v[k]);
                    }
                    return out;
                }

                return v;
            }

            // value empty = remove the key; a new key goes before source
            void set (const juce::String& key, const juce::String& value)
            {
                const int i = line (key);

                if (value.isEmpty())
                {
                    if (i >= 0)
                        front.remove (i);
                    return;
                }

                if (i >= 0)
                    front.set (i, key + ": " + value);
                else
                {
                    const int s = line ("source");
                    front.insert (s < 0 ? front.size() : s, key + ": " + value);
                }
            }

            bool ours() const { return ok && get ("source") == todoSource; }

            juce::Array<juce::var> comments() const
            {
                juce::Array<juce::var> out;
                auto v = get ("comments").trim().trimCharactersAtStart ("[").trimCharactersAtEnd ("]");

                for (auto& s : juce::StringArray::fromTokens (v, ",", {}))
                    if (s.trim().containsOnly ("0123456789") && s.trim().isNotEmpty())
                        out.add (s.trim().getIntValue());

                return out;
            }

            // The text under "## <head>" up to the next "## " heading
            juce::String section (const juce::String& head) const
            {
                int s, e;
                return find (head, s, e) ? body.substring (s, e).trim() : juce::String();
            }

            void setSection (const juce::String& head, const juce::String& text)
            {
                int s, e;

                if (find (head, s, e))
                    body = body.substring (0, s) + text + "\n" + (e < body.length() ? "\n" : "") + body.substring (e);
                else
                    body << (body.isEmpty() || body.endsWithChar ('\n') ? "" : "\n") << (body.isEmpty() ? "" : "\n")
                         << "## " << head << "\n" << text << "\n";
            }

            juce::String text() const
            {
                return "---\n" + front.joinIntoString ("\n") + "\n---\n" + body;
            }

        private:
            bool find (const juce::String& head, int& s, int& e) const
            {
                const juce::String h = "## " + head + "\n";
                int at = body.startsWith (h) ? 0 : body.indexOf ("\n" + h);

                if (at < 0)
                    return false;

                if (! body.startsWith (h))
                    at += 1;

                s = at + h.length();
                const int next = body.indexOf (s, "\n## ");
                e = next < 0 ? body.length() : next + 1;
                return true;
            }
        };

        // One todo as the list ops show it
        juce::var todoEntry (const juce::File& f, const TodoFile& t)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("file", f.getFileName());
            o->setProperty ("title", t.get ("title"));
            o->setProperty ("status", t.get ("status"));
            o->setProperty ("created", t.get ("created"));
            if (auto u = t.get ("updated"); u.isNotEmpty())
                o->setProperty ("updated", u);
            if (auto c = t.get ("component"); c.isNotEmpty())
                o->setProperty ("component", c);
            o->setProperty ("comments", t.comments());
            o->setProperty ("description", t.section ("Description"));
            o->setProperty ("done", t.section ("Done when"));
            return juce::var (o);
        }

        // The todo named by cmd.file in the todo folder; error text or empty
        juce::String todoByName (DawdContext& ctx, const juce::var& cmd, juce::File& out)
        {
            auto name = cmd.getProperty ("file", {}).toString().trim();

            if (name.isEmpty())
                return "file missing: the name of a todo file in the todo folder (listUiTodos names them)";

            if (name.containsAnyOf ("/\\") || name.startsWithChar ('.') || ! name.endsWith (".md"))
                return "invalid file: \"" + name + "\" (a file name in the todo folder like 2026-12-20-timeline-zoom.md; listUiTodos names them)";

            out = todoFolder (ctx).getChildFile (name);

            if (! out.existsAsFile())
                return "unknown todo: " + name + " (listUiTodos names them)";

            if (! TodoFile (out).ours())
                return "not a todo from comments on the UI: " + name + " (unidaw only changes the files it wrote, source: " + todoSource + ")";

            return {};
        }

        // Sets which comments name the file: those at the indexes in `at`
        // (all = every comment that names it now loses it). true = changed.
        bool linkComments (juce::Array<juce::var>& list, const juce::String& file, const juce::Array<int>& at)
        {
            bool changed = false;

            for (int i = 0; i < list.size(); ++i)
            {
                juce::Array<juce::var> names;
                if (auto* a = list[i].getProperty ("todos", {}).getArray())
                    names = *a;

                const bool want = at.contains (i), has = names.contains (file);

                if (want == has)
                    continue;

                if (want)
                    names.add (file);
                else
                    names.removeAllInstancesOf (file);

                auto c = list[i].clone();
                if (names.isEmpty())
                    c.getDynamicObject()->removeProperty ("todos");
                else
                    c.getDynamicObject()->setProperty ("todos", names);
                list.set (i, c);
                changed = true;
            }

            return changed;
        }
    }

    // uiTodoSettings {folder?}: the folder the agent writes the todos into —
    // absolute, ~/…, or relative to the project ("" = default "todos").
    // Applies to this unidaw (config folder), not to the song; no version.
    juce::var opUiTodoSettings (DawdContext& ctx, const juce::var& cmd)
    {
        if (cmd.hasProperty ("folder"))
        {
            auto v = cmd.getProperty ("folder", {});

            if (! v.isString() && ! v.isVoid())
                return err ("folder must be text: a path (absolute, ~/... or relative to the project), \"\" = the default todos");

            auto f = v.toString().trim();

            if (f.containsChar ('\n') || f.containsChar ('\0') || f.length() > 1000)
                return err ("invalid folder: one path, at most 1000 characters");

            if (f == defaultTodoFolder)
                f = {};

            auto* o = new juce::DynamicObject();
            o->setProperty ("folder", f);

            if (! todoSettingsFile (ctx).replaceWithText (juce::JSON::toString (juce::var (o)) + "\n"))
                return err ("cannot write " + todoSettingsFile (ctx).getFullPathName());
        }

        return todoSettingsReply (ctx);
    }

    // sendUiComments {ids?, view?, titles?}: the comments (default: all not
    // sent yet) go to the running agent of the chat as one message; it
    // writes todos from them with writeUiTodo. view: the view of the UI they
    // were written in, titles: {component id: title of the panel} (the UI
    // knows them). Marks the comments sent (time and turn of the chat).
    juce::var opSendUiComments (DawdContext& ctx, const juce::var& cmd)
    {
        if (! ctx.agent->running())
            return err ("no agent running: start it in the Agent tab (agentStart) first");

        auto list = readComments (ctx);
        juce::Array<int> at;

        if (cmd.hasProperty ("ids"))
        {
            if (auto e = commentsByIds (list, cmd.getProperty ("ids", {}), at); e.isNotEmpty())
                return err (e.replace ("comments must be", "ids must be"));

            if (at.isEmpty())
                return err ("ids is empty: name the comments to send, or leave ids out for all not sent yet");
        }
        else
        {
            for (int i = 0; i < list.size(); ++i)
                if (! list[i].hasProperty ("sent"))
                    at.add (i);

            if (at.isEmpty())
                return err (list.isEmpty() ? "no comments yet: comment on the UI first (setUiComment)"
                                           : "all comments are sent already: ids sends them again");
        }

        std::sort (at.begin(), at.end());
        auto view = cmd.getProperty ("view", {}).toString().trim();
        auto titles = cmd.getProperty ("titles", {});
        auto all = numbered (list);

        juce::String text;
        text << "Turn these comments on the unidaw Flow UI into todos. Call writeUiTodo {title, description, done, "
                "component, comments} once per issue: title short, description what the user noticed and what to "
                "change, done when the todo is finished (one checkable sentence), component the panel id, comments "
                "the ids it covers - several comments on the same issue go into one todo. If a todo for the issue "
                "exists already (listUiTodos), change it with updateUiTodo instead of writing a second one. Then list "
                "the files you wrote. One comment per line as JSON (id; component: panel id; title: its name in the UI; view: the "
                "view of the UI; x/y: the spot in the panel, 0..1 of its width and height, none = the whole panel):";

        for (int i : at)
        {
            auto& c = all[i];
            auto comp = c.getProperty ("component", {}).toString();
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", c.getProperty ("id", {}));
            o->setProperty ("component", comp);
            if (auto t = titles.getProperty (comp, {}).toString().trim(); t.isNotEmpty())
                o->setProperty ("title", t.substring (0, 80));
            if (view.isNotEmpty())
                o->setProperty ("view", view.substring (0, 80));
            if (c.hasProperty ("x"))
            {
                o->setProperty ("x", c.getProperty ("x", {}));
                o->setProperty ("y", c.getProperty ("y", {}));
            }
            o->setProperty ("text", c.getProperty ("text", {}));
            text << "\n" << juce::JSON::toString (juce::var (o), true);
        }

        int since = 0;
        ctx.agent->eventsSince (std::numeric_limits<int>::max(), since);

        const juce::String context = "Comments on the UI: " + juce::String (at.size()) + (at.size() == 1 ? " comment" : " comments");

        auto message = sendToAgent (ctx, text, context);

        if (message.error.isNotEmpty())
            return err (message.error);

        // While the agent works the comments wait: their step is not known yet
        const int turn = message.waiting ? 0 : ctx.agent->turn();
        juce::Array<juce::var> sent;

        for (int i : at)
        {
            auto c = list[i].clone();
            c.getDynamicObject()->setProperty ("sent", now());
            if (turn > 0)
                c.getDynamicObject()->setProperty ("sentTurn", turn);
            else
                c.getDynamicObject()->removeProperty ("sentTurn");
            list.set (i, c);
            sent.add (c.getProperty ("id", {}));
        }

        if (! writeComments (ctx, list, nextId (ctx, list)))
            return err ("cannot write " + commentsFile (ctx).getFullPathName());

        auto folder = todoFolder (ctx);
        auto r = resultObj (true, { { "sent", sent }, { "since", since }, { "message", message.message },
                                    { "folder", folder.getFullPathName() }, { "comments", numbered (list) },
                                    { "seq", (juce::int64) uiCommentSeq() } });

        if (message.waiting)
            r.getDynamicObject()->setProperty ("waiting", true);
        else
            r.getDynamicObject()->setProperty ("turn", turn);

        return r;
    }

    // writeUiTodo {title, description, done, component?, comments?}: one todo
    // as a Markdown file in the todo folder; the comments it covers name the
    // file (todos). The file belongs to the user: no version, no undo.
    juce::var opWriteUiTodo (DawdContext& ctx, const juce::var& cmd)
    {
        auto title = cmd.getProperty ("title", {}).toString().trim();
        auto description = cmd.getProperty ("description", {}).toString().trim();
        auto done = cmd.getProperty ("done", {}).toString().trim();
        auto comp = cmd.getProperty ("component", {}).toString().trim();

        if (auto e = checkTodoFields (cmd, true); e.isNotEmpty())
            return err (e);

        auto list = readComments (ctx);
        juce::Array<int> at;

        if (cmd.hasProperty ("comments"))
            if (auto e = commentsByIds (list, cmd.getProperty ("comments", {}), at); e.isNotEmpty())
                return err (e);

        std::sort (at.begin(), at.end());
        auto dir = todoFolder (ctx);

        if (! dir.isDirectory() && ! dir.createDirectory().wasOk())
            return err ("cannot create the todo folder " + dir.getFullPathName() + " (uiTodoSettings sets another)");

        auto date = juce::Time::getCurrentTime().formatted ("%Y-%m-%d");
        auto base = date + "-" + todoSlug (title);
        auto file = dir.getChildFile (base + ".md");

        for (int n = 2; file.exists(); ++n)
            file = dir.getChildFile (base + "-" + juce::String (n) + ".md");

        juce::StringArray ids;
        for (int i : at)
            ids.add (list[i].getProperty ("id", {}).toString());

        juce::String md;
        md << "---\n"
           << "title: " << yamlQuoted (title) << "\n"
           << "status: open\n"
           << "created: " << date << "\n";
        if (comp.isNotEmpty())
            md << "component: " << comp << "\n";
        if (! ids.isEmpty())
            md << "comments: [" << ids.joinIntoString (", ") << "]\n";
        md << "source: unidaw-ui-comments\n"
           << "---\n"
           << "## Description\n" << description << "\n\n"
           << "## Done when\n" << done << "\n";

        if (! file.replaceWithText (md))
            return err ("cannot write " + file.getFullPathName());

        for (int i : at)
        {
            auto c = list[i].clone();
            auto todos = c.getProperty ("todos", {});
            juce::Array<juce::var> names;
            if (auto* a = todos.getArray())
                names = *a;
            names.addIfNotAlreadyThere (file.getFileName());
            c.getDynamicObject()->setProperty ("todos", names);
            list.set (i, c);
        }

        if (! at.isEmpty() && ! writeComments (ctx, list, nextId (ctx, list)))
            return err ("cannot write " + commentsFile (ctx).getFullPathName());

        return resultObj (true, { { "file", file.getFileName() }, { "path", file.getFullPathName() },
                                  { "folder", dir.getFullPathName() }, { "comments", numbered (list) } });
    }

    // listUiTodos: the todos unidaw wrote into the todo folder (source
    // unidaw-ui-comments), by file name; other Markdown files there are left
    // out. Read-only.
    juce::var opListUiTodos (DawdContext& ctx, const juce::var&)
    {
        auto dir = todoFolder (ctx);
        juce::Array<juce::var> todos;

        if (dir.isDirectory())
        {
            auto files = dir.findChildFiles (juce::File::findFiles, false, "*.md");
            std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b) {
                return a.getFileName() < b.getFileName();
            });

            for (auto& f : files)
                if (TodoFile t (f); t.ours())
                    todos.add (todoEntry (f, t));
        }

        return resultObj (true, { { "todos", todos }, { "folder", dir.getFullPathName() } });
    }

    // updateUiTodo {file, title?, description?, done?, component?, comments?}:
    // changes the given fields of a todo in place — the file name stays, the
    // rest of the file (other fields, own sections) too; component "" or null
    // removes it; comments replaces the list, and the comments name the file
    // exactly when they are in it. Sets updated.
    juce::var opUpdateUiTodo (DawdContext& ctx, const juce::var& cmd)
    {
        juce::File file;

        if (auto e = todoByName (ctx, cmd, file); e.isNotEmpty())
            return err (e);

        if (! (cmd.hasProperty ("title") || cmd.hasProperty ("description") || cmd.hasProperty ("done")
               || cmd.hasProperty ("component") || cmd.hasProperty ("comments")))
            return err ("nothing to change: give title, description, done, component or comments");

        if (auto e = checkTodoFields (cmd, false); e.isNotEmpty())
            return err (e);

        auto list = readComments (ctx);
        juce::Array<int> at;

        if (cmd.hasProperty ("comments"))
            if (auto e = commentsByIds (list, cmd.getProperty ("comments", {}), at); e.isNotEmpty())
                return err (e);

        std::sort (at.begin(), at.end());
        TodoFile t (file);

        if (cmd.hasProperty ("title"))
            t.set ("title", yamlQuoted (cmd.getProperty ("title", {}).toString().trim()));

        if (cmd.hasProperty ("component"))
            t.set ("component", cmd.getProperty ("component", {}).toString().trim());

        if (cmd.hasProperty ("comments"))
        {
            juce::StringArray ids;
            for (int i : at)
                ids.add (list[i].getProperty ("id", {}).toString());
            t.set ("comments", ids.isEmpty() ? juce::String() : "[" + ids.joinIntoString (", ") + "]");
        }

        if (cmd.hasProperty ("description"))
            t.setSection ("Description", cmd.getProperty ("description", {}).toString().trim());

        if (cmd.hasProperty ("done"))
            t.setSection ("Done when", cmd.getProperty ("done", {}).toString().trim());

        t.set ("updated", juce::Time::getCurrentTime().formatted ("%Y-%m-%d"));

        if (! file.replaceWithText (t.text()))
            return err ("cannot write " + file.getFullPathName());

        if (cmd.hasProperty ("comments") && linkComments (list, file.getFileName(), at)
            && ! writeComments (ctx, list, nextId (ctx, list)))
            return err ("cannot write " + commentsFile (ctx).getFullPathName());

        return resultObj (true, { { "file", file.getFileName() }, { "path", file.getFullPathName() },
                                  { "todo", todoEntry (file, TodoFile (file)) }, { "comments", numbered (list) } });
    }

    // deleteUiTodo {file}: deletes a todo file unidaw wrote; no comment
    // names it any more.
    juce::var opDeleteUiTodo (DawdContext& ctx, const juce::var& cmd)
    {
        juce::File file;

        if (auto e = todoByName (ctx, cmd, file); e.isNotEmpty())
            return err (e);

        auto gone = todoEntry (file, TodoFile (file));

        if (! file.deleteFile())
            return err ("cannot delete " + file.getFullPathName());

        auto list = readComments (ctx);

        if (linkComments (list, file.getFileName(), {}) && ! writeComments (ctx, list, nextId (ctx, list)))
            return err ("cannot write " + commentsFile (ctx).getFullPathName());

        return resultObj (true, { { "file", file.getFileName() }, { "path", file.getFullPathName() },
                                  { "todo", gone }, { "comments", numbered (list) } });
    }
}
