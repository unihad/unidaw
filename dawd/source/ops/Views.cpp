#include "Ops.h"
#include "../Resources.h"

// Views of the Flow UI (decision 2026-12-06-ui-layout-and-view-model,
// docs/ui-konzept-v0-3.md): a view is a JSON file with the arrangement of
// the components — format "unidaw-view", version 1, title, description,
// color (one of VIEW_COLORS, the colour scheme of the UI while the view is
// shown; missing = violet), windows [{id, layout, collapsed?, floating?,
// popovers?, topbar?, …}] (topbar: groups of the top bar, missing = all). Built-in
// views ship in views/ (bundled resource, read-only); own views live in
// <config>/views/<name>.json. The file name is the address ([a-z0-9-]).
// The working copy (active view, unsaved changes) stays in the browser.
// A layout is the workplace, not the song: no guard, no version, no node
// action, no undo.
namespace dawd
{
    namespace
    {
        // Colour schemes of a view: fixed names, the colours live in flow.html
        // (decision 2026-12-08-colour-scheme-per-view)
        const juce::StringArray viewColors { "violet", "blue", "teal", "green", "amber", "rose" };

        // Groups of the top bar a window may choose (field topbar of a window;
        // missing = all). The view menu and the search field are always there.
        // Same names as TOPBAR_GROUPS in flow.html
        const juce::StringArray topbarGroups { "project", "transport", "record", "export", "settings", "help" };

        juce::String colorOf (const juce::var& view)
        {
            auto c = view.getProperty ("color", {}).toString();
            return viewColors.contains (c) ? c : viewColors[0];
        }

        juce::File builtInDir()
        {
            return resourceDir ("views");
        }

        juce::File ownDir (DawdContext& ctx)
        {
            return ctx.configDir.getChildFile ("views");
        }

        bool validName (const juce::String& n)
        {
            return n.isNotEmpty() && n.length() <= 64 && ! n.startsWithChar ('-')
                && n.containsOnly ("abcdefghijklmnopqrstuvwxyz0123456789-");
        }

        juce::File builtInFile (const juce::String& name)
        {
            return validName (name) ? builtInDir().getChildFile (name + ".json") : juce::File();
        }

        juce::File ownFile (DawdContext& ctx, const juce::String& name)
        {
            return validName (name) ? ownDir (ctx).getChildFile (name + ".json") : juce::File();
        }

        bool isBuiltIn (const juce::String& name)
        {
            return builtInFile (name).existsAsFile();
        }

        juce::var err (const juce::String& e)
        {
            return resultObj (false, { { "error", e } });
        }

        juce::String badName (const juce::String& n)
        {
            return "invalid view name: \"" + n + "\" (a-z, 0-9 and -, up to 64 characters)";
        }

        // Empty = fine; otherwise the error text
        juce::String checkView (const juce::var& v)
        {
            if (! v.isObject())
                return "view must be an object";

            if (v.getProperty ("format", {}).toString() != "unidaw-view")
                return "view needs format \"unidaw-view\"";

            if ((int) v.getProperty ("version", 0) != 1)
                return "view needs version 1";

            if (auto t = v.getProperty ("title", {}); ! t.isVoid() && ! t.isString())
                return "title must be a string";

            if (auto c = v.getProperty ("color", {}); ! c.isVoid() && ! (c.isString() && viewColors.contains (c.toString())))
                return "color must be one of " + viewColors.joinIntoString (", ");

            auto windows = v.getProperty ("windows", {});

            if (! windows.isArray() || windows.size() == 0)
                return "view needs windows [{id, layout}]";

            bool main = false;

            for (int i = 0; i < windows.size(); ++i)
            {
                auto w = windows[i];
                auto id = w.getProperty ("id", {}).toString();

                if (! w.isObject() || id.isEmpty())
                    return "window " + juce::String (i + 1) + " needs an id";

                if (! w.getProperty ("layout", {}).isObject())
                    return "window " + id + " needs a layout";

                if (auto tb = w.getProperty ("topbar", {}); ! tb.isVoid())
                {
                    const auto bad = "window " + id + ": topbar must be a list of " + topbarGroups.joinIntoString (", ");

                    if (! tb.isArray())
                        return bad;

                    for (auto& g : *tb.getArray())
                        if (! g.isString() || ! topbarGroups.contains (g.toString()))
                            return bad;
                }

                main = main || id == "main";
            }

            return main ? juce::String() : juce::String ("view needs a window with id \"main\"");
        }

        juce::var summary (const juce::File& f, bool builtIn)
        {
            auto json = juce::JSON::parse (f);
            auto* o = new juce::DynamicObject();
            o->setProperty ("name", f.getFileNameWithoutExtension());
            o->setProperty ("title", json.getProperty ("title", f.getFileNameWithoutExtension()));
            o->setProperty ("description", json.getProperty ("description", ""));
            o->setProperty ("color", colorOf (json));
            o->setProperty ("builtIn", builtIn);

            if (! builtIn)
                o->setProperty ("updated", f.getLastModificationTime().toISO8601 (true));

            return juce::var (o);
        }

        bool writeView (const juce::File& f, const juce::var& v)
        {
            if (! f.getParentDirectory().createDirectory())
                return false;

            juce::TemporaryFile tmp (f);

            return tmp.getFile().replaceWithText (juce::JSON::toString (v) + "\n")
                && tmp.overwriteTargetFileWithTemporary();
        }
    }

    juce::var opListViews (DawdContext& ctx, const juce::var&)
    {
        // Built-in views in the order of their field "order" (Arrange first),
        // then by name
        juce::Array<juce::var> list;
        std::vector<std::pair<int, juce::File>> builtIns;

        for (auto& f : builtInDir().findChildFiles (juce::File::findFiles, false, "*.json"))
            if (auto json = juce::JSON::parse (f); validName (f.getFileNameWithoutExtension()) && json.isObject())
                builtIns.emplace_back ((int) json.getProperty ("order", 1000), f);

        std::sort (builtIns.begin(), builtIns.end(), [] (const auto& a, const auto& b) {
            return a.first != b.first ? a.first < b.first : a.second.getFileName() < b.second.getFileName();
        });

        for (auto& [order, f] : builtIns)
            list.add (summary (f, true));

        juce::Array<juce::var> own;

        for (auto& f : ownDir (ctx).findChildFiles (juce::File::findFiles, false, "*.json"))
            if (auto n = f.getFileNameWithoutExtension(); validName (n) && ! isBuiltIn (n) && juce::JSON::parse (f).isObject())
                own.add (summary (f, false));

        std::sort (own.begin(), own.end(), [] (const juce::var& a, const juce::var& b) {
            return a.getProperty ("title", {}).toString().compareNatural (b.getProperty ("title", {}).toString()) < 0;
        });
        list.addArray (own);

        return resultObj (true, { { "views", list } });
    }

    juce::var opGetView (DawdContext& ctx, const juce::var& cmd)
    {
        auto name = cmd.getProperty ("name", {}).toString();

        if (name.isEmpty())
            return err ("no name (listViews names them)");

        auto f = isBuiltIn (name) ? builtInFile (name) : ownFile (ctx, name);

        if (! f.existsAsFile())
            return err ("unknown view: " + name + " (listViews names them)");

        auto view = juce::JSON::parse (f);

        if (! view.isObject())
            return err ("view " + name + " is not valid JSON");

        return resultObj (true, { { "name", name }, { "builtIn", isBuiltIn (name) }, { "view", view } });
    }

    juce::var opSaveView (DawdContext& ctx, const juce::var& cmd)
    {
        auto name = cmd.getProperty ("name", {}).toString();

        if (name.isEmpty())
            return err ("no name");

        if (! validName (name))
            return err (badName (name));

        if (isBuiltIn (name))
            return err ("built-in view: save it under another name");

        auto view = cmd.getProperty ("view", {});

        if (auto e = checkView (view); e.isNotEmpty())
            return err ("invalid view: " + e);

        // The file name is the address, the title what the user reads
        view = view.clone();

        if (view.getProperty ("title", {}).toString().isEmpty())
            view.getDynamicObject()->setProperty ("title", name);

        view.getDynamicObject()->removeProperty ("name");

        auto f = ownFile (ctx, name);
        const bool existed = f.existsAsFile();

        if (! writeView (f, view))
            return err ("cannot write " + f.getFullPathName());

        return resultObj (true, { { "name", name }, { "created", ! existed } });
    }

    juce::var opRenameView (DawdContext& ctx, const juce::var& cmd)
    {
        auto name = cmd.getProperty ("name", {}).toString();
        auto to = cmd.getProperty ("to", name).toString();
        auto title = cmd.getProperty ("title", {});

        if (name.isEmpty())
            return err ("no name");

        if (isBuiltIn (name))
            return err ("built-in view: it cannot be renamed");

        auto from = ownFile (ctx, name);

        if (! from.existsAsFile())
            return err ("unknown view: " + name + " (listViews names them)");

        if (to == name && ! cmd.hasProperty ("title"))
            return err ("rename needs to (new name) or title");

        if (! validName (to))
            return err (badName (to));

        if (to != name && (isBuiltIn (to) || ownFile (ctx, to).existsAsFile()))
            return err ("a view named " + to + " exists already");

        if (cmd.hasProperty ("title") && title.toString().trim().isEmpty())
            return err ("title must not be empty");

        auto view = juce::JSON::parse (from);

        if (! view.isObject())
            return err ("view " + name + " is not valid JSON");

        if (cmd.hasProperty ("title"))
            view.getDynamicObject()->setProperty ("title", title.toString().trim());

        if (! writeView (ownFile (ctx, to), view))
            return err ("cannot write " + ownFile (ctx, to).getFullPathName());

        if (to != name)
            from.deleteFile();

        return resultObj (true, { { "name", to }, { "title", view.getProperty ("title", to) } });
    }

    juce::var opDeleteView (DawdContext& ctx, const juce::var& cmd)
    {
        auto name = cmd.getProperty ("name", {}).toString();

        if (name.isEmpty())
            return err ("no name");

        if (isBuiltIn (name))
            return err ("built-in view: it cannot be deleted");

        auto f = ownFile (ctx, name);

        if (! f.existsAsFile())
            return err ("unknown view: " + name + " (listViews names them)");

        if (! f.deleteFile())
            return err ("cannot delete " + f.getFullPathName());

        return resultObj (true, { { "name", name } });
    }
}
