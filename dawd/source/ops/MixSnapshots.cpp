#include "Ops.h"
#include "../InstrumentLayers.h"
#include "../Automation.h"
#include "../EngineHelpers.h"
#include "../PluginSettings.h"

// Mixer snapshots (ARCHITECTURE.md, mixer snapshots): the state of the mixer
// under a name — fader and pan of the tracks, groups and Main, mute/solo,
// the levels of the edges (sends), dry/wet and the parameters and settings of
// every module. They belong to the project, not to a node:
// <project>/mix-snapshots.json, format "unidaw-mix-snapshots", version 1.
// Saving and deleting change no song (no version, no undo, like the
// comments on the UI); recall is one op that sets the values, one node action
// "Song: Mix" and one undo step. Recall only sets values: a track, module or
// edge that is no longer there is skipped and named in the reply, nothing is
// created or removed. Tracks are addressed by name, modules and groups by id
// (with the plugin name as a check), edges by their ends.
namespace dawd
{
    namespace
    {
        const int maxName = 60;

        juce::var err (const juce::String& e)
        {
            return resultObj (false, { { "error", e } });
        }

        juce::File snapshotsFile (DawdContext& ctx)
        {
            return ctx.tree->projectDir.getChildFile ("mix-snapshots.json");
        }

        juce::Array<juce::var> readSnapshots (DawdContext& ctx)
        {
            juce::Array<juce::var> out;
            auto f = snapshotsFile (ctx);

            if (! f.existsAsFile())
                return out;

            const auto json = juce::JSON::parse (f);   // named: the list points into it

            if (auto* list = json.getProperty ("snapshots", {}).getArray())
                for (auto& s : *list)
                    if (s.isObject() && s.getProperty ("name", {}).toString().isNotEmpty())
                        out.add (s);

            return out;
        }

        bool writeSnapshots (DawdContext& ctx, const juce::Array<juce::var>& list)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("format", "unidaw-mix-snapshots");
            o->setProperty ("version", 1);
            o->setProperty ("snapshots", list);

            auto f = snapshotsFile (ctx);
            juce::TemporaryFile tmp (f);

            return tmp.getFile().replaceWithText (juce::JSON::toString (juce::var (o)) + "\n")
                && tmp.overwriteTargetFileWithTemporary();
        }

        int indexOf (const juce::Array<juce::var>& list, const juce::String& name)
        {
            for (int i = 0; i < list.size(); ++i)
                if (list[i].getProperty ("name", {}).toString().equalsIgnoreCase (name))
                    return i;

            return -1;
        }

        double round (double v, double f)
        {
            return std::round (v * f) / f;
        }

        // The set value of a parameter: without a curve the explicit one,
        // with a curve the base value (like the faders, Automation.cpp)
        float setValueOf (te::AutomatableParameter& p)
        {
            return p.getCurve().getNumPoints() > 0 ? p.getCurrentBaseValue() : p.getCurrentExplicitValue();
        }

        // Edge end as stored: tracks by name (indexes move), the rest by id
        void putEnd (juce::DynamicObject& o, te::Edit& edit, const char* key, const juce::String& id)
        {
            if (id.startsWithChar ('t'))
            {
                auto tracks = userTracks (edit);
                auto i = id.substring (1).getIntValue();

                if (i >= 0 && i < tracks.size())
                {
                    o.setProperty (juce::String (key) + "Track", tracks[i]->getName());
                    return;
                }
            }

            o.setProperty (key, id);
        }

        juce::String endOf (te::Edit& edit, const juce::var& e, const char* key)
        {
            if (auto name = e.getProperty (juce::String (key) + "Track", {}).toString(); name.isNotEmpty())
            {
                for (auto* t : userTracks (edit))
                    if (laneGroupOf (*t) == nullptr && t->getName() == name)
                        return trackNodeId (edit, *t);

                return {};
            }

            return e.getProperty (key, {}).toString();
        }

        te::AudioTrack* trackByName (te::Edit& edit, const juce::String& name)
        {
            for (auto* t : userTracks (edit))
                if (laneGroupOf (*t) == nullptr && t->getName() == name)
                    return t;

            return nullptr;
        }

        juce::var capture (DawdContext& ctx, const juce::String& name)
        {
            auto& edit = *ctx.edit;
            juce::Array<juce::var> tracks, groups, edges, modules;

            for (auto* t : userTracks (edit))
            {
                if (laneGroupOf (*t) != nullptr)
                    continue;   // lanes run into their track; which one plays is structure (laneActive)

                auto* o = new juce::DynamicObject();
                o->setProperty ("name", t->getName());
                o->setProperty ("mute", t->isMuted (false));
                o->setProperty ("solo", t->isSolo (false));

                if (auto* ft = faderTrackOf (edit, *t))
                    if (auto* vol = ft->getVolumePlugin())
                    {
                        o->setProperty ("volumeDb", round (faderSetDb (*vol), 100.0));
                        o->setProperty ("pan", round (faderSetPan (*vol), 1000.0));
                    }

                tracks.add (juce::var (o));
            }

            for (auto& id : groupIds (edit))
                if (auto* g = findGroupTrack (edit, id))
                {
                    auto* o = new juce::DynamicObject();
                    o->setProperty ("id", id);
                    o->setProperty ("name", moduleLabel (*g));
                    o->setProperty ("mute", g->isMuted (false));

                    if (auto* f = groupFaderOf (edit, *g))
                        if (auto* vol = f->getVolumePlugin())
                        {
                            o->setProperty ("volumeDb", round (faderSetDb (*vol), 100.0));
                            o->setProperty ("pan", round (faderSetPan (*vol), 1000.0));
                        }

                    groups.add (juce::var (o));
                }

            for (auto& [from, to] : routingEdges (edit))
            {
                auto* o = new juce::DynamicObject();
                putEnd (*o, edit, "from", from);
                putEnd (*o, edit, "to", to);
                o->setProperty ("level", edgeLevel (edit, from, to));
                edges.add (juce::var (o));
            }

            for (auto& id : moduleIds (edit))
            {
                auto* mt = findModuleTrack (edit, id);
                auto* p = mt != nullptr ? modulePlugin (*mt) : nullptr;

                if (p == nullptr)
                    continue;

                auto* o = new juce::DynamicObject();
                o->setProperty ("id", id);
                o->setProperty ("plugin", p->getName());
                o->setProperty ("wet", moduleWet (*mt));

                auto* params = new juce::DynamicObject();

                for (auto* ap : p->getAutomatableParameters())
                    params->setProperty (ap->paramID, setValueOf (*ap));

                o->setProperty ("params", juce::var (params));

                auto* settings = new juce::DynamicObject();

                for (auto& st : pluginSettings (*p))
                    settings->setProperty (st.name, st.get());

                o->setProperty ("settings", juce::var (settings));

                if (auto* filter = layerFilterOf (*mt))   // instrument layer: filter, level, pan
                {
                    auto* layer = new juce::DynamicObject();
                    filter->getSettings().writeTo (*layer);
                    o->setProperty ("layer", juce::var (layer));
                }

                modules.add (juce::var (o));
            }

            auto* main = new juce::DynamicObject();

            if (auto* mb = mainBusTrack (edit))
                if (auto* vol = mb->getVolumePlugin())
                    main->setProperty ("volumeDb", round (faderSetDb (*vol), 100.0));

            auto* s = new juce::DynamicObject();
            s->setProperty ("name", name);
            s->setProperty ("created", juce::Time::getCurrentTime().toISO8601 (true));
            s->setProperty ("tracks", tracks);
            s->setProperty ("groups", groups);
            s->setProperty ("main", juce::var (main));
            s->setProperty ("edges", edges);
            s->setProperty ("modules", modules);
            return juce::var (s);
        }

        // Short view of a snapshot for lists: no parameter values
        juce::var summary (const juce::var& s)
        {
            auto count = [&] (const char* key) { auto* a = s.getProperty (key, {}).getArray(); return a != nullptr ? a->size() : 0; };
            auto* o = new juce::DynamicObject();
            o->setProperty ("name", s.getProperty ("name", {}));
            o->setProperty ("created", s.getProperty ("created", {}));
            o->setProperty ("tracks", count ("tracks"));
            o->setProperty ("groups", count ("groups"));
            o->setProperty ("edges", count ("edges"));
            o->setProperty ("modules", count ("modules"));
            return juce::var (o);
        }

        juce::String checkName (const juce::var& cmd, juce::String& name)
        {
            name = cmd.getProperty ("name", {}).toString().trim();

            if (name.isEmpty())
                return "name must not be empty";

            if (name.length() > maxName)
                return "name too long (max " + juce::String (maxName) + " characters)";

            return {};
        }
    }

    juce::Array<juce::var> mixSnapshotNames (DawdContext& ctx)
    {
        juce::Array<juce::var> out;

        if (ctx.tree)
            for (auto& s : readSnapshots (ctx))
                out.add (s.getProperty ("name", {}));

        return out;
    }

    // listMixSnapshots: name, created and what is in each (counts)
    juce::var opListMixSnapshots (DawdContext& ctx, const juce::var&)
    {
        juce::Array<juce::var> list;

        for (auto& s : readSnapshots (ctx))
            list.add (summary (s));

        return resultObj (true, { { "snapshots", list } });
    }

    // saveMixSnapshot {name}: the mixer as it is now; the same name (any
    // case) replaces the old snapshot in its place
    juce::var opSaveMixSnapshot (DawdContext& ctx, const juce::var& cmd)
    {
        juce::String name;

        if (auto e = checkName (cmd, name); e.isNotEmpty())
            return err (e);

        auto list = readSnapshots (ctx);
        auto snap = capture (ctx, name);
        const int at = indexOf (list, name);

        if (at >= 0)
            list.set (at, snap);
        else
            list.add (snap);

        if (! writeSnapshots (ctx, list))
            return err ("cannot write " + snapshotsFile (ctx).getFileName());

        auto res = summary (snap);
        res.getDynamicObject()->setProperty ("ok", true);
        res.getDynamicObject()->setProperty ("replaced", at >= 0);
        return res;
    }

    // deleteMixSnapshot {name}
    juce::var opDeleteMixSnapshot (DawdContext& ctx, const juce::var& cmd)
    {
        juce::String name;

        if (auto e = checkName (cmd, name); e.isNotEmpty())
            return err (e);

        auto list = readSnapshots (ctx);
        const int at = indexOf (list, name);

        if (at < 0)
            return err ("no such snapshot: " + name);

        const auto stored = list[at].getProperty ("name", {});
        list.remove (at);

        if (! writeSnapshots (ctx, list))
            return err ("cannot write " + snapshotsFile (ctx).getFileName());

        return resultObj (true, { { "deleted", stored } });
    }

    // recallMixSnapshot {name}: sets the stored values; what is missing now
    // is skipped (skipped: texts). One node action, one undo step (executeOp).
    juce::var opRecallMixSnapshot (DawdContext& ctx, const juce::var& cmd)
    {
        juce::String name;

        if (auto e = checkName (cmd, name); e.isNotEmpty())
            return err (e);

        auto list = readSnapshots (ctx);
        const int at = indexOf (list, name);

        if (at < 0)
            return err ("no such snapshot: " + name);

        const auto snap = list[at];
        auto& edit = *ctx.edit;
        juce::StringArray skipped;
        int nTracks = 0, nGroups = 0, nEdges = 0, nModules = 0, nParams = 0;

        auto setFader = [] (te::VolumeAndPanPlugin& vol, const juce::var& o)
        {
            if (o.hasProperty ("volumeDb"))
                vol.setVolumeDb ((float) juce::jlimit (-100.0, 6.0, (double) o.getProperty ("volumeDb", 0.0)));

            if (o.hasProperty ("pan"))
                vol.setPan ((float) juce::jlimit (-1.0, 1.0, (double) o.getProperty ("pan", 0.0)));
        };

        // Modules of frozen chains rest — their parameters would not be heard
        // and would no longer match the frozen audio
        juce::StringArray frozenModules;
        auto tracks = userTracks (edit);

        for (int i = 0; i < tracks.size(); ++i)
            if (laneGroupOf (*tracks[i]) == nullptr && frozenTrackError (ctx, i).isNotEmpty())
            {
                juce::StringArray complex, sends;
                frozenModules.addArray (ownChainOf (edit, "t" + juce::String (i), complex, sends));
            }

        if (auto* a = snap.getProperty ("tracks", {}).getArray())
            for (auto& o : *a)
            {
                const auto tname = o.getProperty ("name", {}).toString();
                auto* t = trackByName (edit, tname);

                if (t == nullptr)
                {
                    skipped.add ("track " + tname + " (not in this song)");
                    continue;
                }

                if (auto* ft = faderTrackOf (edit, *t))
                    if (auto* vol = ft->getVolumePlugin())
                        setFader (*vol, o);

                // Mute and solo are listening aids (like trackMix)
                if (const bool m = o.getProperty ("mute", false); m != t->isMuted (false))
                    listenMute (ctx, *t, m);

                t->setSolo ((bool) o.getProperty ("solo", false));
                ++nTracks;
            }

        if (auto* a = snap.getProperty ("groups", {}).getArray())
            for (auto& o : *a)
            {
                const auto id = o.getProperty ("id", {}).toString();
                auto* g = findGroupTrack (edit, id);

                if (g == nullptr || groupIdFor (edit, id) != id)
                {
                    skipped.add ("group " + o.getProperty ("name", id).toString() + " (not in this song)");
                    continue;
                }

                if (auto* f = groupFaderOf (edit, *g))
                    if (auto* vol = f->getVolumePlugin())
                        setFader (*vol, o);

                if (const bool m = o.getProperty ("mute", false); m != g->isMuted (false))
                    listenMute (ctx, *g, m);

                ++nGroups;
            }

        if (auto main = snap.getProperty ("main", {}); main.hasProperty ("volumeDb"))
            if (auto* mb = mainBusTrack (edit))
                if (auto* vol = mb->getVolumePlugin())
                    setFader (*vol, main);

        if (auto* a = snap.getProperty ("edges", {}).getArray())
            for (auto& e : *a)
            {
                const auto from = endOf (edit, e, "from"), to = endOf (edit, e, "to");
                const auto label = e.getProperty ("fromTrack", e.getProperty ("from", {})).toString() + " -> "
                                 + e.getProperty ("toTrack", e.getProperty ("to", {})).toString();

                if (from.isEmpty() || to.isEmpty() || edgeSend (edit, from, to) == nullptr)
                {
                    skipped.add ("send " + label + " (not connected now)");
                    continue;
                }

                const double level = e.getProperty ("level", 1.0);

                if (std::abs (edgeLevel (edit, from, to) - level) > 1.0e-6)
                    if (setEdgeLevel (edit, from, to, level).isNotEmpty())
                    {
                        skipped.add ("send " + label);
                        continue;
                    }

                ++nEdges;
            }

        if (auto* a = snap.getProperty ("modules", {}).getArray())
            for (auto& o : *a)
            {
                const auto id = o.getProperty ("id", {}).toString();
                const auto pname = o.getProperty ("plugin", {}).toString();
                auto* mt = findModuleTrack (edit, id);
                auto* p = mt != nullptr && moduleIdFor (edit, id) == id ? modulePlugin (*mt) : nullptr;

                if (p == nullptr || p->getName() != pname)
                {
                    skipped.add (id + " " + pname + " (not in this song)");
                    continue;
                }

                if (frozenModules.contains (id))
                {
                    skipped.add (id + " " + pname + " (on a frozen track)");
                    continue;
                }

                if (const double wet = o.getProperty ("wet", 1.0); std::abs (moduleWet (*mt) - wet) > 1.0e-4)
                    setModuleWet (edit, id, wet);

                if (o.hasProperty ("layer"))
                    if (auto* filter = ensureLayerFilter (*mt))
                    {
                        LayerSettings s;

                        if (s.readFrom (o.getProperty ("layer", {})).isEmpty())
                            filter->setSettings (s);
                    }

                if (auto* params = o.getProperty ("params", {}).getDynamicObject())
                    for (auto* ap : p->getAutomatableParameters())
                        if (params->hasProperty (ap->paramID))
                        {
                            const auto v = (float) (double) params->getProperty (ap->paramID);

                            if (std::abs (setValueOf (*ap) - v) > 1.0e-6f)
                            {
                                ap->setParameter (v, juce::sendNotification);
                                ++nParams;
                            }
                        }

                if (auto* settings = o.getProperty ("settings", {}).getDynamicObject())
                    for (auto& st : pluginSettings (*p))
                        if (settings->hasProperty (st.name))
                        {
                            juce::var v;

                            if (checkSetting (st, settings->getProperty (st.name), v).isEmpty() && v != st.get())
                            {
                                st.set (v);
                                ++nParams;
                            }
                        }

                ++nModules;
            }

        auto* params = new juce::DynamicObject();
        params->setProperty ("name", snap.getProperty ("name", {}));
        recordNodeAction (ctx, "process", "recallMixSnapshot", juce::var (params), {}, true);

        auto* applied = new juce::DynamicObject();
        applied->setProperty ("tracks", nTracks);
        applied->setProperty ("groups", nGroups);
        applied->setProperty ("sends", nEdges);
        applied->setProperty ("modules", nModules);
        applied->setProperty ("parameters", nParams);

        juce::Array<juce::var> sk;

        for (auto& s : skipped)
            sk.add (s);

        return resultObj (true, { { "name", snap.getProperty ("name", {}) },
                                  { "applied", juce::var (applied) },
                                  { "skipped", sk },
                                  { "note", "mute and solo come back as listening aids; undo takes the recall back" } });
    }
}
