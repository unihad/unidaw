#include "Ops.h"
#include "../OpRegistry.h"
#include "../Resources.h"
#include "../TreeState.h"

// Test projects: one JSON file per feature in test-projects/ (bundled
// resource). It holds a title, a description and a list of commands that
// build the project from a fresh seed — material, effects, settings. Built
// from ops, not shipped as files: reproducible, and the audio comes from
// built-in instruments (no license chain beyond the repo).
namespace dawd
{
    namespace
    {
        juce::File testProjectsDir()
        {
            return resourceDir ("test-projects");
        }

        juce::Array<juce::File> testProjectFiles()
        {
            auto files = testProjectsDir().findChildFiles (juce::File::findFiles, false, "*.json");
            files.sort();
            return files;
        }

        // "$DIR" at the start of a string parameter = the folder of this
        // copy: a test project that opens a second song next to it
        // ("$DIR-b", several open projects) keeps it in the same place
        juce::var withDir (const juce::var& c, const juce::File& dir)
        {
            auto* o = c.getDynamicObject();

            if (o == nullptr)
                return c;

            auto copy = c.clone();

            for (auto& kv : o->getProperties())
                if (kv.value.isString() && kv.value.toString().startsWith ("$DIR"))
                    copy.getDynamicObject()->setProperty (kv.name, dir.getFullPathName()
                                                                    + kv.value.toString().substring (4));

            return copy;
        }

        // Open projects (active and parked) in dir or next to it ("$DIR-b")
        juce::StringArray projectsBelow (DawdContext& ctx, const juce::File& dir)
        {
            juce::StringArray out;
            auto list = executeOp (ctx, "listProjects", {}).getProperty ("projects", {});

            for (int i = 0; i < list.size(); ++i)
                if (auto d = list[i].getProperty ("dir", {}).toString(); d.startsWith (dir.getFullPathName()))
                    out.add (d);

            return out;
        }

        juce::var summary (const juce::File& f, const juce::var& json)
        {
            return resultObj (true, { { "name", f.getFileNameWithoutExtension() },
                                      { "title", json.getProperty ("title", f.getFileNameWithoutExtension()) },
                                      { "description", json.getProperty ("description", {}) } });
        }
    }

    juce::var opListTestProjects (DawdContext&, const juce::var&)
    {
        juce::Array<juce::var> list;

        for (auto& f : testProjectFiles())
            if (auto json = juce::JSON::parse (f); json.isObject())
            {
                auto s = summary (f, json);
                s.getDynamicObject()->removeProperty ("ok");
                list.add (s);
            }

        return resultObj (true, { { "projects", list } });
    }

    juce::var opOpenTestProject (DawdContext& ctx, const juce::var& cmd)
    {
        auto name = cmd.getProperty ("name", {}).toString();

        if (name.isEmpty())
            return resultObj (false, { { "error", "no name (listTestProjects names them)" } });

        auto file = testProjectsDir().getChildFile (name + ".json");

        if (! name.containsOnly ("abcdefghijklmnopqrstuvwxyz0123456789-") || ! file.existsAsFile())
            return resultObj (false, { { "error", "unknown test project: " + name + " (listTestProjects names them)" } });

        auto json = juce::JSON::parse (file);
        auto commands = json.getProperty ("commands", {});

        if (! json.isObject() || ! commands.isArray())
            return resultObj (false, { { "error", "test project " + name + " has no commands" } });

        // Default folder: a fresh one per open, so an earlier try stays as
        // it was — all of a project under <config>/test-projects/<name>/,
        // which tools/test_project_cleanup.sh deletes as a whole
        auto dir = cmd.hasProperty ("dir")
                     ? juce::File (cmd.getProperty ("dir", {}).toString())
                     : ctx.configDir.getChildFile ("test-projects").getChildFile (name)
                           .getChildFile (name + "-" + juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S"))
                           .getNonexistentSibling (false);

        // Checked before closing the open song: a failing open leaves it open
        if (TreeState::treeFile (dir).existsAsFile())
            return resultObj (false, { { "error", "dir already has a tree: " + dir.getFullPathName() } });

        // keepOpen: the running song stays open (parked, several open
        // projects); otherwise it is closed — and if that makes a parked
        // project active, the seed parks it again
        juce::String treeClosed;
        const bool keepOpen = cmd.getProperty ("keepOpen", false);

        if (ctx.tree && ! keepOpen)
        {
            treeClosed = ctx.tree->projectDir.getFullPathName();

            if (auto r = executeOp (ctx, "treeClose", {}); ! (bool) r.getProperty ("ok", false))
                return resultObj (false, { { "error", r.getProperty ("error", "cannot close the open song") } });
        }

        auto seed = new juce::DynamicObject();
        seed->setProperty ("dir", dir.getFullPathName());
        seed->setProperty ("label", json.getProperty ("title", name));
        seed->setProperty ("keepOpen", true);

        if (auto r = executeOp (ctx, "treeSeed", juce::var (seed)); ! (bool) r.getProperty ("ok", false))
            return resultObj (false, { { "error", r.getProperty ("error", "seed failed") }, { "treeClosed", treeClosed } });

        for (int i = 0; i < commands.size(); ++i)
        {
            auto c = withDir (commands[i], dir);
            auto op = c.getProperty ("op", {}).toString();
            auto r = op.isEmpty() || op == "batch" || op == "quit" || op == "openTestProject"
                       ? resultObj (false, { { "error", "op not allowed: " + op } })
                       : executeOp (ctx, op, c);

            if (! (bool) r.getProperty ("ok", false))
            {
                // Half-built projects stay on disk for a look, but closed —
                // also a second song it opened (several open projects)
                for (auto& p : projectsBelow (ctx, dir))
                {
                    auto close = new juce::DynamicObject();
                    close->setProperty ("project", p);
                    executeOp (ctx, "treeClose", juce::var (close));
                }

                // The project file is read now, the binary at start: a rebuilt
                // unidaw that still runs the old binary is the likely cause
                auto reason = binaryReplaced() ? juce::String::fromUTF8 (" — unidaw was rebuilt after it started: restart it to use the new build")
                                               : juce::String();

                return resultObj (false, { { "error", "test project " + name + ", step " + juce::String (i + 1) + " ("
                                                        + op + "): " + r.getProperty ("error", "failed").toString() + reason },
                                           { "dir", dir.getFullPathName() }, { "treeClosed", treeClosed } });
            }
        }

        // A second song it opened is parked: its build steps are no undo
        // steps either (the active one is cleared by executeOp, clearsUndo)
        for (auto& slot : ctx.parked)
            if (slot.tree && slot.tree->projectDir.getFullPathName().startsWith (dir.getFullPathName()))
                slot.undoHistory.reset();

        auto result = summary (file, json);
        auto* o = result.getDynamicObject();
        o->setProperty ("dir", dir.getFullPathName());
        o->setProperty ("node", ctx.tree ? ctx.tree->current : 0);
        o->setProperty ("openAutomation", json.getProperty ("openAutomation", juce::Array<juce::var>()));
        o->setProperty ("treeClosed", treeClosed);

        // Its guide (guides/*.json with testProject = name) starts at once
        if (auto g = startGuideFor (ctx, name); g.isObject())
            o->setProperty ("guide", g);

        return result;
    }
}
