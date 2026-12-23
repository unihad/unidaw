#include "Ops.h"
#include "../OpRegistry.h"

// One search over everything (global search, command palette of the Flow
// UI): ops, tracks, clips, nodes of the song tree, plugins, presets of the
// modules in the song, samples, recipes, views and the unidaw projects on
// this computer. The kinds come from the ops that already search them
// (listPlugins, findPresets, findSamples, findRecipes, listViews,
// findProjects, state, treeState, routing) — search only merges,
// so every hit matches what the op of its kind finds. scope narrows to
// some kinds (a component searches only its own), limit is per kind;
// plugin narrows presets to one module, filter passes the narrowing of a
// component (class of a plugin, kind/status/tags of a recipe …) to the op
// of the one kind in scope. Read-only: no guard, no node action, no undo;
// tracks, clips, nodes and presets need an open song and are left out
// without one.
namespace dawd
{
    namespace
    {
        const juce::StringArray& searchKinds()
        {
            static const juce::StringArray kinds { "op", "track", "clip", "node", "plugin", "preset", "sample", "recipe", "view", "project" };
            return kinds;
        }

        juce::var obj (std::initializer_list<std::pair<juce::Identifier, juce::var>> props)
        {
            auto o = new juce::DynamicObject();

            for (auto& p : props)
                if (! p.second.isVoid())
                    o->setProperty (p.first, p.second);

            return juce::var (o);
        }

        // Rank of a text for the query: 0 = no match (a word missing), 3 =
        // the text starts with the query, 2 = every word starts a word of
        // the text, 1 = every word is somewhere in it
        int rankOf (const juce::String& text, const juce::String& query, const juce::StringArray& words)
        {
            auto t = text.toLowerCase();

            for (auto& w : words)
                if (! t.contains (w))
                    return 0;

            if (t.startsWith (query))
                return 3;

            for (auto& w : words)
            {
                bool start = t.startsWith (w);

                for (int i = t.indexOf (w); i > 0 && ! start; i = t.indexOf (i + 1, w))
                    start = ! juce::CharacterFunctions::isLetterOrDigit (t[i - 1]);

                if (! start)
                    return 1;
            }

            return 2;
        }

        juce::var runOp (DawdContext& ctx, const char* name, const juce::var& params)
        {
            auto* def = findOp (name);
            return def != nullptr ? def->fn (ctx, params) : juce::var();
        }

        // The narrowing of a component (filter) under the parameters of the
        // search: query and limit of the search win
        juce::var withFilter (const juce::var& filter, const juce::var& params)
        {
            auto o = new juce::DynamicObject();

            if (auto* f = filter.getDynamicObject())
                for (auto& p : f->getProperties())
                    o->setProperty (p.name, p.value);

            if (auto* q = params.getDynamicObject())
                for (auto& p : q->getProperties())
                    o->setProperty (p.name, p.value);

            return juce::var (o);
        }

        // A hit with every field of the entry its op returned
        juce::var copyOf (const juce::var& entry)
        {
            auto o = new juce::DynamicObject();

            if (auto* e = entry.getDynamicObject())
                for (auto& p : e->getProperties())
                    o->setProperty (p.name, p.value);

            return juce::var (o);
        }

        // Hits of one kind, best rank first, stable within a rank
        struct Ranked { int rank; juce::var hit; };

        void addGroup (juce::Array<juce::var>& groups, const juce::String& kind, std::vector<Ranked> hits,
                       int limit, const juce::String& error = {})
        {
            std::stable_sort (hits.begin(), hits.end(), [] (const Ranked& a, const Ranked& b) { return a.rank > b.rank; });
            juce::Array<juce::var> list;

            for (auto& h : hits)
                if (list.size() < limit)
                    list.add (h.hit);

            groups.add (obj ({ { "kind", kind }, { "total", (int) hits.size() }, { "hits", list },
                               { "error", error.isEmpty() ? juce::var() : juce::var (error) } }));
        }
    }

    // search {query, scope? (kind or list of kinds), limit? (per kind, default 8, at most 50),
    //         plugin? (presets of this module only), filter? (object for the op of the one kind in scope)}
    juce::var opSearch (DawdContext& ctx, const juce::var& cmd)
    {
        auto query = cmd.getProperty ("query", {}).toString().trim().toLowerCase();
        auto words = juce::StringArray::fromTokens (query, true);
        words.removeEmptyStrings();

        if (words.isEmpty())
            return resultObj (false, { { "error", "query is empty: give one or more words" } });

        juce::StringArray scope;
        auto scopeArg = cmd.getProperty ("scope", {});

        if (auto* a = scopeArg.getArray())
            for (auto& s : *a)
                scope.add (s.toString());
        else if (scopeArg.toString().isNotEmpty())
            scope.addTokens (scopeArg.toString(), ", ", {});

        scope.removeEmptyStrings();

        for (auto& s : scope)
            if (! searchKinds().contains (s))
                return resultObj (false, { { "error", "unknown scope: " + s + " (one of " + searchKinds().joinIntoString (", ") + ")" } });

        if (scope.isEmpty())
            scope = searchKinds();

        static const juce::StringArray filterKinds { "plugin", "preset", "sample", "recipe" };
        auto filter = cmd.getProperty ("filter", {});

        if (! filter.isVoid())
        {
            if (filter.getDynamicObject() == nullptr)
                return resultObj (false, { { "error", "filter must be an object, e.g. {\"class\": \"instrument\"}" } });

            if (scope.size() != 1 || ! filterKinds.contains (scope[0]))
                return resultObj (false, { { "error", "filter needs exactly one scope of " + filterKinds.joinIntoString (", ") } });
        }

        // presets of one module: id or name, like every op that takes a plugin
        juce::String onlyModule;

        if (auto m = cmd.getProperty ("plugin", {}).toString(); m.isNotEmpty())
        {
            if (ctx.edit == nullptr)
                return resultObj (false, { { "error", "no edit" } });

            auto rt = runOp (ctx, "routing", obj ({}));
            auto modules = rt.getProperty ("plugins", {});

            if (auto* list = modules.getArray())
                for (auto& x : *list)
                    if (x.getProperty ("id", {}).toString() == m || x.getProperty ("label", {}).toString().equalsIgnoreCase (m)
                        || x.getProperty ("name", {}).toString().equalsIgnoreCase (m))
                        onlyModule = x.getProperty ("id", {}).toString();

            if (onlyModule.isEmpty())
                return resultObj (false, { { "error", "no such module: " + m } });
        }

        const int limit = juce::jlimit (1, 50, (int) cmd.getProperty ("limit", 8));
        const bool song = ctx.edit != nullptr;
        juce::Array<juce::var> groups;

        for (auto& kind : searchKinds())
        {
            if (! scope.contains (kind))
                continue;

            std::vector<Ranked> hits;

            if (kind == "op")
            {
                for (auto& def : opTable())
                    if (auto r = rankOf (def.name, query, words))
                        hits.push_back ({ r, obj ({ { "title", juce::String (def.name) }, { "op", juce::String (def.name) },
                                                    { "family", juce::String (def.kind) }, { "mutating", def.mutating } }) });

                addGroup (groups, kind, hits, limit);
            }
            else if (kind == "track" || kind == "clip")
            {
                if (! song)
                    continue;

                auto st = runOp (ctx, "state", obj ({ { "only", juce::Array<juce::var> { "trackList" } } }));

                // Lanes (takes, the first clip of a track) are tracks of their
                // own in the list: no track hit, their clips name the track
                // they belong to (dest) — index stays the lane, the clip's address
                auto* tracks = st.getProperty ("trackList", {}).getArray();
                auto nameAt = [tracks] (const juce::var& index)
                {
                    for (auto& t : *tracks)
                        if (t.getProperty ("index", {}) == index)
                            return t.getProperty ("name", {}).toString();

                    return juce::String();
                };

                if (tracks != nullptr)
                    for (auto& t : *tracks)
                    {
                        const bool lane = (int) t.getProperty ("dest", -1) >= 0;
                        auto name = t.getProperty ("name", {}).toString();

                        if (kind == "track")
                        {
                            if (auto r = lane ? 0 : rankOf (name, query, words))
                                hits.push_back ({ r, obj ({ { "title", name }, { "track", name }, { "index", t.getProperty ("index", {}) },
                                                            { "type", t.getProperty ("type", {}) } }) });
                            continue;
                        }

                        auto owner = lane ? nameAt (t.getProperty ("dest", {})) : name;

                        if (auto* clips = t.getProperty ("clips", {}).getArray())
                            for (auto& c : *clips)
                            {
                                auto clip = c.getProperty ("name", {}).toString();

                                // the track name counts too: "bass riff" finds the clip Riff on Bass
                                if (auto r = juce::jmax (rankOf (clip, query, words), rankOf (clip + " " + owner, query, words) > 0 ? 1 : 0))
                                    hits.push_back ({ r, obj ({ { "title", clip }, { "name", clip }, { "track", owner },
                                                                { "lane", lane ? juce::var (name) : juce::var() },
                                                                { "index", t.getProperty ("index", {}) },
                                                                { "type", c.getProperty ("type", {}) },
                                                                { "start", c.getProperty ("start", {}) },
                                                                { "length", c.getProperty ("length", {}) } }) });
                            }
                    }

                addGroup (groups, kind, hits, limit);
            }
            else if (kind == "node")
            {
                if (! ctx.tree)
                    continue;

                // label first, the note and "#<id>" count too
                auto ts = runOp (ctx, "treeState", obj ({ { "compact", true } }));
                const int current = (int) ts.getProperty ("current", 0);

                if (auto* nodes = ts.getProperty ("nodes", {}).getArray())
                    for (auto& n : *nodes)
                    {
                        auto label = n.getProperty ("label", {}).toString();
                        auto note = n.getProperty ("note", {}).toString();
                        const int id = (int) n.getProperty ("id", 0);

                        if (auto r = juce::jmax (rankOf (label, query, words),
                                                 rankOf (label + " " + note + " #" + juce::String (id), query, words) > 0 ? 1 : 0))
                            hits.push_back ({ r, obj ({ { "title", label.isNotEmpty() ? label : "#" + juce::String (id) }, { "node", id },
                                                        { "label", label }, { "note", note.isNotEmpty() ? juce::var (note) : juce::var() },
                                                        { "status", n.getProperty ("status", {}) }, { "favorite", n.getProperty ("favorite", {}) },
                                                        { "current", id == current } }) });
                    }

                addGroup (groups, kind, hits, limit);
            }
            else if (kind == "plugin")
            {
                auto r = runOp (ctx, "listPlugins", withFilter (filter, obj ({ { "query", query } })));

                if (auto* list = r.getProperty ("plugins", {}).getArray())
                    for (auto& p : *list)
                    {
                        auto name = p.getProperty ("name", {}).toString();
                        hits.push_back ({ juce::jmax (1, rankOf (name, query, words)),
                                          obj ({ { "title", name }, { "name", name }, { "format", p.getProperty ("format", {}) },
                                                 { "uid", p.getProperty ("uid", {}) }, { "class", p.getProperty ("class", {}) },
                                                 { "vendor", p.getProperty ("vendor", {}) } }) });
                    }

                // During the plugin scan after the start: the plugins scanned so far
                addGroup (groups, kind, hits, limit,
                          ! r.getProperty ("ok", true) ? r.getProperty ("error", {}).toString()
                          : r.getProperty ("scanning", false) ? juce::String::fromUTF8 ("still scanning plugins — more show up when the scan is done")
                                                              : juce::String());
            }
            else if (kind == "preset")
            {
                if (! song)
                    continue;

                // presets of every module in the song (findPresets per module)
                auto rt = runOp (ctx, "routing", obj ({}));

                if (auto* modules = rt.getProperty ("plugins", {}).getArray())
                    for (auto& m : *modules)
                    {
                        auto id = m.getProperty ("id", {}).toString();

                        if (onlyModule.isNotEmpty() && id != onlyModule)
                            continue;

                        auto label = m.getProperty ("label", {}).toString();
                        auto module = label.isNotEmpty() ? label : m.getProperty ("name", {}).toString();
                        auto r = runOp (ctx, "findPresets", withFilter (filter, obj ({ { "plugin", id }, { "query", query }, { "limit", limit } })));

                        if (auto* list = r.getProperty ("presets", {}).getArray())
                            for (auto& e : *list)
                            {
                                auto name = e.getProperty ("name", {}).toString();
                                auto load = e.getProperty ("kind", {}).toString() == "sound"
                                              ? obj ({ { "plugin", id }, { "sound", e.getProperty ("id", {}) } })
                                          : e.getProperty ("source", {}).toString() == "program"
                                              ? obj ({ { "plugin", id }, { "program", e.getProperty ("program", {}) } })
                                              : obj ({ { "plugin", id }, { "path", e.getProperty ("path", {}) }, { "program", e.getProperty ("program", {}) } });

                                hits.push_back ({ juce::jmax (1, rankOf (name, query, words)),
                                                  obj ({ { "title", name }, { "name", name }, { "plugin", id }, { "module", module },
                                                         { "category", e.getProperty ("category", {}) }, { "load", load } }) });
                            }
                    }

                addGroup (groups, kind, hits, limit);
            }
            else if (kind == "sample")
            {
                auto r = runOp (ctx, "findSamples", withFilter (filter, obj ({ { "query", query }, { "limit", limit } })));

                // every field of findSamples (channels, category …), name as title
                if (auto* list = r.getProperty ("samples", {}).getArray())
                    for (auto& s : *list)
                    {
                        auto h = copyOf (s);
                        h.getDynamicObject()->setProperty ("title", s.getProperty ("name", {}));
                        hits.push_back ({ 1, h });
                    }

                addGroup (groups, kind, hits, limit, r.getProperty ("ok", true) ? juce::String() : r.getProperty ("error", {}).toString());

                // findSamples stops at limit: its total is the real count;
                // hint and indexing (library still being read) come along
                if (auto* g = groups.getReference (groups.size() - 1).getDynamicObject())
                    for (auto key : { "total", "hint", "indexing" })
                        if (r.hasProperty (key))
                            g->setProperty (key, r.getProperty (key, {}));
            }
            else if (kind == "recipe")
            {
                auto r = runOp (ctx, "findRecipes", withFilter (filter, obj ({ { "query", query }, { "limit", limit } })));

                // every field of findRecipes (status, tags, plugins, stats …);
                // its kind as recipeKind — kind is the kind of the hit
                if (auto* list = r.getProperty ("recipes", {}).getArray())
                    for (auto& x : *list)
                    {
                        auto h = copyOf (x);
                        auto* o = h.getDynamicObject();
                        o->removeProperty ("kind");
                        o->setProperty ("recipeKind", x.getProperty ("kind", {}));
                        hits.push_back ({ 1, h });
                    }

                addGroup (groups, kind, hits, limit, r.getProperty ("ok", true) ? juce::String() : r.getProperty ("error", {}).toString());

                if (auto* g = groups.getReference (groups.size() - 1).getDynamicObject(); r.hasProperty ("matched"))
                    g->setProperty ("total", r.getProperty ("matched", {}));
            }
            else if (kind == "view")
            {
                auto r = runOp (ctx, "listViews", obj ({}));

                if (auto* list = r.getProperty ("views", {}).getArray())
                    for (auto& v : *list)
                    {
                        auto title = v.getProperty ("title", {}).toString();
                        auto name = v.getProperty ("name", {}).toString();

                        if (auto rank = juce::jmax (rankOf (title, query, words), rankOf (name, query, words)))
                            hits.push_back ({ rank, obj ({ { "title", title.isNotEmpty() ? title : name }, { "name", name },
                                                           { "builtIn", v.getProperty ("builtIn", {}) } }) });
                    }

                addGroup (groups, kind, hits, limit);
            }
            else if (kind == "project")
            {
                auto r = runOp (ctx, "findProjects", obj ({ { "query", query }, { "limit", 200 } }));

                // every field of findProjects (dir, folder, modified, open,
                // active), the folder name as title; findProjects sorts
                if (auto* list = r.getProperty ("projects", {}).getArray())
                    for (auto& p : *list)
                    {
                        auto h = copyOf (p);
                        h.getDynamicObject()->setProperty ("title", p.getProperty ("name", {}));
                        hits.push_back ({ juce::jmax (1, rankOf (p.getProperty ("name", {}).toString(), query, words)), h });
                    }

                addGroup (groups, kind, hits, limit);

                if (auto* g = groups.getReference (groups.size() - 1).getDynamicObject(); r.hasProperty ("indexing"))
                    g->setProperty ("indexing", true);
            }
        }

        return resultObj (true, { { "query", query }, { "groups", groups } });
    }
}
