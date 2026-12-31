#include "Ops.h"

#include <atomic>

// Decisions of a project (ARCHITECTURE.md, decisions in the project): what
// is fixed in this song — "Vocals stay dry", "No sidechain on the bass" —,
// written down by the user or the agent. The song goal says where the song
// should go, a decision what must not change on the way. They live in
// <project>/decisions.json, format "unidaw-decisions", version 1. Like the
// song goal a note about the project, not the song: no version, no node
// action, no song undo (the UI offers Undo after a delete).
// The agent gets them with state and in the chat with the user's message
// (decisionsForAgent, sendToAgent in ops/Agent.cpp).
namespace dawd
{
    namespace
    {
        const int maxText = 300;
        const int maxDecisions = 50;

        // Counts changes of any project, so every open window of the UI
        // follows a change by the agent or another window (position.decisionSeq)
        std::atomic<uint32_t> changeSeq { 0 };

        juce::var err (const juce::String& e)
        {
            return resultObj (false, { { "error", e } });
        }

        juce::File decisionsFile (const juce::File& projectDir)
        {
            return projectDir.getChildFile ("decisions.json");
        }

        juce::File decisionsFile (DawdContext& ctx)
        {
            return decisionsFile (ctx.tree->projectDir);
        }

        int idNumber (const juce::var& d)
        {
            auto id = d.getProperty ("id", {}).toString();
            return id.startsWithChar ('d') ? id.substring (1).getIntValue() : 0;
        }

        struct Decisions
        {
            juce::Array<juce::var> list;   // {id, text, created}, in the order they were made
            int next = 1;
        };

        Decisions readDecisions (const juce::File& projectDir)
        {
            Decisions d;
            auto json = juce::JSON::parse (decisionsFile (projectDir));

            if (auto* list = json.getProperty ("decisions", {}).getArray())
                for (auto& x : *list)
                    if (x.isObject() && idNumber (x) > 0 && x.getProperty ("text", {}).toString().isNotEmpty())
                        d.list.add (x);

            d.next = juce::jmax (1, (int) json.getProperty ("next", 1));

            for (auto& x : d.list)
                d.next = juce::jmax (d.next, idNumber (x) + 1);

            return d;
        }

        Decisions readDecisions (DawdContext& ctx)
        {
            return readDecisions (ctx.tree->projectDir);
        }

        bool writeDecisions (DawdContext& ctx, const Decisions& d)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("format", "unidaw-decisions");
            o->setProperty ("version", 1);
            o->setProperty ("next", d.next);
            o->setProperty ("decisions", d.list);

            auto f = decisionsFile (ctx);
            juce::TemporaryFile tmp (f);

            if (! tmp.getFile().replaceWithText (juce::JSON::toString (juce::var (o)) + "\n")
                || ! tmp.overwriteTargetFileWithTemporary())
                return false;

            ++changeSeq;
            return true;
        }

        juce::String writeError (DawdContext& ctx)
        {
            return "cannot write " + decisionsFile (ctx).getFullPathName();
        }

        int indexOf (const Decisions& d, const juce::String& id)
        {
            for (int i = 0; i < d.list.size(); ++i)
                if (d.list[i].getProperty ("id", {}).toString() == id)
                    return i;

            return -1;
        }

        juce::var reply (const Decisions& d, const juce::var& changed = {})
        {
            auto r = resultObj (true, { { "decisions", d.list }, { "seq", (juce::int64) decisionSeq() } });

            if (! changed.isVoid())
                r.getDynamicObject()->setProperty ("decision", changed);

            return r;
        }

        juce::var makeDecision (const juce::String& id, const juce::String& text, const juce::var& created)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", id);
            o->setProperty ("text", text);
            o->setProperty ("created", created);
            return juce::var (o);
        }
    }

    uint32_t decisionSeq()
    {
        return changeSeq.load();
    }

    juce::Array<juce::var> decisionList (DawdContext& ctx)
    {
        juce::Array<juce::var> out;

        if (ctx.tree)
            for (auto& d : readDecisions (ctx).list)
            {
                auto* o = new juce::DynamicObject();
                o->setProperty ("id", d.getProperty ("id", {}));
                o->setProperty ("text", d.getProperty ("text", {}));
                out.add (juce::var (o));
            }

        return out;
    }

    // Any thread (agentSendDirect): reads only the file, which is replaced in
    // one piece. known: what the chat got last
    juce::String decisionsForAgent (const juce::File& projectDir, const juce::String& known)
    {
        if (projectDir == juce::File())
            return {};

        const auto project = "the project \"" + projectDir.getFileName() + "\"";
        const auto list = readDecisions (projectDir).list;
        juce::String block;

        if (! list.isEmpty())
        {
            block << "[Decisions of " << project << " - keep to them:\n";

            for (auto& d : list)
                block << d.getProperty ("id", {}).toString() << ": " << d.getProperty ("text", {}).toString() << "\n";

            block << "]";
        }
        else if (known.isNotEmpty())
            block << "[No decisions in " << project << ": the ones you got before do not apply (any more).\n]";

        return block == known ? juce::String() : block;
    }

    juce::var opListDecisions (DawdContext& ctx, const juce::var&)
    {
        return reply (readDecisions (ctx));
    }

    // setDecision {text} adds one, {id, text} changes it
    juce::var opSetDecision (DawdContext& ctx, const juce::var& cmd)
    {
        auto d = readDecisions (ctx);
        int at = -1;

        if (cmd.hasProperty ("id"))
        {
            const auto id = cmd.getProperty ("id", {}).toString().trim();
            at = indexOf (d, id);

            if (at < 0)
                return err ("unknown decision: " + id + " (listDecisions names them)");
        }

        const auto v = cmd.getProperty ("text", {});
        const auto text = v.toString().trim();

        if (! v.isString() || text.isEmpty())
            return err ("no text: say what is fixed in this song, e.g. \"Vocals stay dry\"");

        if (text.length() > maxText || text.containsAnyOf ("\r\n"))
            return err ("the text is too long: one line, at most " + juce::String (maxText) + " characters");

        // The same decision twice (the agent writes down what the user
        // already did): an error that names it
        for (int i = 0; i < d.list.size(); ++i)
            if (i != at && d.list[i].getProperty ("text", {}).toString().equalsIgnoreCase (text))
                return err ("already decided: " + d.list[i].getProperty ("id", {}).toString() + " says the same");

        juce::var changed;

        if (at < 0)
        {
            if (d.list.size() >= maxDecisions)
                return err ("the project has " + juce::String (maxDecisions) + " decisions already: delete one first");

            changed = makeDecision ("d" + juce::String (d.next++), text, juce::Time::getCurrentTime().toISO8601 (true));
            d.list.add (changed);
        }
        else
        {
            const auto old = d.list[at];
            changed = makeDecision (old.getProperty ("id", {}).toString(), text, old.getProperty ("created", {}));
            d.list.set (at, changed);
        }

        if (! writeDecisions (ctx, d))
            return err (writeError (ctx));

        return reply (d, changed);
    }

    // deleteDecision {id}: the id is not used again
    juce::var opDeleteDecision (DawdContext& ctx, const juce::var& cmd)
    {
        const auto id = cmd.getProperty ("id", {}).toString().trim();

        if (id.isEmpty())
            return err ("no id: the decision to delete (listDecisions names them)");

        auto d = readDecisions (ctx);
        const int at = indexOf (d, id);

        if (at < 0)
            return err ("unknown decision: " + id + " (listDecisions names them)");

        const auto gone = d.list[at];
        d.list.remove (at);

        if (! writeDecisions (ctx, d))
            return err (writeError (ctx));

        return reply (d, gone);
    }
}
