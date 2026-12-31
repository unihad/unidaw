#include "Ops.h"
#include "../EngineHelpers.h"

// Compact project: throw non-favorite material out globally.
// Background operation over the whole tree — no node action (the node
// does not become acted by it). Destructive, hence two-step:
// treeCompactPreview (read-only) returns the plan and a plan token,
// treeCompact runs only with the token of the current plan.
//
// Rules (the favorites are the selection criteria):
// - Node stays: seed, node favorite (treeFavorite — marks the whole
//   path), node with material favorites (select actions) and every ancestor
//   of a staying node. All other nodes go, together with their edit files.
// - Material goes only in nodes with material favorites that are not a
//   node favorite (that protects everything). There a clip stays if it
//   is a favorite or touches a favorite section; a section
//   stays if it is a favorite or a staying clip touches it
//   — the others go together with their time range (removeTime; staying
//   clips do not touch them, only automation is cut at their
//   boundaries), the following sections and clips move up (no gaps). A track
//   stays if it carries a staying clip or a staying lane runs into it.
//   Frozen tracks together with their lanes stay untouched (otherwise the
//   frozen audio no longer fits); falling sections cut both the same.
// - Base snapshots stay (treeReset brings back the state before
//   compacting), media files on disk stay — except warp and
//   clip FX files (warpClip, media/<name>-warp<n>.wav; processClip,
//   media/<Clip>-fx<n>.wav) that nothing points to afterwards.
namespace dawd
{
    namespace
    {
        struct NodePrune
        {
            int node = 0;
            juce::Array<te::Clip*> clips;
            juce::Array<te::MarkerClip*> sections;
            juce::Array<int> tracks;            // old indices, ascending
            juce::Array<int> trackMap;          // old index -> new, -1 = drops out
        };

        // Staying nodes: seed, node favorites, nodes with material
        // favorites and their ancestors
        juce::Array<int> keptNodes (const TreeState& t)
        {
            juce::Array<int> kept;

            for (auto& n : t.nodes)
                if (n.id == t.root || n.favorite || n.hasFavorites())
                    for (auto* cur = t.find (n.id); cur != nullptr; cur = t.find (cur->parent))
                        kept.addIfNotAlreadyThere (cur->id);

            return kept;
        }

        // Does the clip touch one of the sections (material may run across
        // section boundaries)?
        bool touches (te::Clip& clip, const juce::Array<te::MarkerClip*>& sections)
        {
            auto s = clip.getPosition().getStart().inSeconds(), e = clip.getPosition().getEnd().inSeconds();

            for (auto* sec : sections)
                if (s < sec->getPosition().getEnd().inSeconds() - 0.001
                    && e > sec->getPosition().getStart().inSeconds() + 0.001)
                    return true;

            return false;
        }

        // What goes in the edit of a node with material favorites
        NodePrune planPrune (te::Edit& edit, const TreeNode& node)
        {
            NodePrune p;
            p.node = node.id;

            auto tracks = userTracks (edit);
            auto sections = sortedSections (edit);
            juce::Array<te::MarkerClip*> favSections, keptSections;
            juce::Array<te::Clip*> keptClips;

            for (auto* sec : sections)
                if (TreeNode::lastSelectOn (node.actions, "favoriteSection", sec->getName(), -1))
                    favSections.add (sec);

            keptSections = favSections;

            // Skip frozen tracks together with their lanes (decision
            // 2026-10-24): their material stays, otherwise the frozen
            // audio no longer fits
            juce::Array<te::AudioTrack*> frozen;

            for (auto* tr : tracks)
                if (freezeTrackOf (edit, laneGroupOf (*tr) != nullptr ? *laneGroupOf (*tr) : *tr) != nullptr)
                    frozen.add (tr);

            for (int i = 0; i < tracks.size(); ++i)
                for (auto* clip : tracks[i]->getClips())
                {
                    if (frozen.contains (tracks[i]))
                        continue;

                    bool keep = TreeNode::lastSelectOn (node.actions, "favoriteClip", clip->getName(), i)
                                || touches (*clip, favSections);

                    if (keep)
                        keptClips.add (clip);
                    else
                        p.clips.add (clip);

                    // A staying clip holds all sections it
                    // touches — also one that only a favorite
                    // section protects (decision 2026-10-24:
                    // no cutting of protected material)
                    if (keep)
                        for (auto* sec : sections)
                            if (touches (*clip, { sec }))
                                keptSections.addIfNotAlreadyThere (sec);
                }

            for (auto* sec : sections)
                if (! keptSections.contains (sec))
                    p.sections.add (sec);

            // Tracks: stays with a staying clip or a staying lane that runs into
            // it (fixed point — lanes hang on group tracks)
            juce::Array<te::AudioTrack*> keptTracks = frozen;

            for (auto* clip : keptClips)
                if (auto* tr = dynamic_cast<te::AudioTrack*> (clip->getTrack()))
                    keptTracks.addIfNotAlreadyThere (tr);

            for (bool changed = true; changed;)
            {
                changed = false;

                for (auto* tr : tracks)
                    if (! keptTracks.contains (tr))
                        for (auto* k : keptTracks)
                            if (laneGroupOf (*k) == tr)
                            {
                                keptTracks.add (tr);
                                changed = true;
                                break;
                            }
            }

            for (int i = 0, next = 0; i < tracks.size(); ++i)
            {
                bool keep = keptTracks.contains (tracks[i]);
                p.trackMap.add (keep ? next++ : -1);

                if (! keep)
                    p.tracks.add (i);
            }

            return p;
        }

        juce::var pruneToVar (const NodePrune& p, te::Edit& edit, const TreeNode& node)
        {
            auto tracks = userTracks (edit);
            juce::Array<juce::var> clips, sections, trackList;

            for (auto* clip : p.clips)
            {
                auto o = new juce::DynamicObject();
                auto* tr = dynamic_cast<te::AudioTrack*> (clip->getTrack());
                auto* group = tr != nullptr ? laneGroupOf (*tr) : nullptr;
                o->setProperty ("track", tracks.indexOf (tr));
                // On a lane the name of its track, as the timeline shows it
                o->setProperty ("trackName", group != nullptr ? group->getName() : clip->getTrack()->getName());
                o->setProperty ("name", clip->getName());
                clips.add (juce::var (o));
            }

            for (auto* sec : p.sections)
                sections.add (sec->getName());

            for (auto i : p.tracks)
            {
                auto o = new juce::DynamicObject();
                o->setProperty ("index", i);
                o->setProperty ("name", tracks[i]->getName());
                trackList.add (juce::var (o));
            }

            auto o = new juce::DynamicObject();
            o->setProperty ("node", node.id);
            o->setProperty ("label", node.label);
            o->setProperty ("clips", clips);
            o->setProperty ("sections", sections);
            o->setProperty ("tracks", trackList);
            return juce::var (o);
        }

        // Throw non-favorite material out of the edit
        void applyPrune (te::Edit& edit, const NodePrune& p)
        {
            const auto offsets = followTempoOffsets (edit);
            const auto beats = sectionBeats (edit);

            for (auto* clip : p.clips)
                clip->removeFromParent();

            // Sections from the back: the following ones move forward by the
            // length — the positions of those before stay valid
            auto secs = p.sections;
            std::sort (secs.begin(), secs.end(), [] (auto* a, auto* b)
                       { return a->getPosition().getStart() > b->getPosition().getStart(); });

            for (auto* sec : secs)
            {
                auto start = sec->getPosition().getStart().inSeconds();
                auto end = sec->getPosition().getEnd().inSeconds();
                sec->removeFromParent();
                removeTime (edit, start, end);
            }

            auto tracks = userTracks (edit);

            for (int i = p.tracks.size(); --i >= 0;)
                edit.deleteTrack (tracks[p.tracks[i]]);

            // Fallen sections take their tempo with them (the offset of the
            // clips that follow the tempo stays in beats); what gets slower
            // through that keeps its notes
            settleTempos (edit, beats);
            keepOffsetBeats (edit, offsets);
        }

        // Re-map track indices in the actions; select actions on
        // fallen material go with it (they no longer have a target)
        void remapActions (TreeNode& node, const NodePrune& p, const juce::StringArray& droppedSections)
        {
            for (int i = node.actions.size(); --i >= 0;)
            {
                auto& a = node.actions.getReference (i);
                auto* po = a.params.getDynamicObject();

                if (po == nullptr)
                    continue;

                if (a.kind == "select" && a.op == "favoriteSection"
                    && droppedSections.contains (po->getProperty ("name").toString()))
                {
                    node.actions.remove (i);
                    continue;
                }

                // Routing edges name tracks as "t<i>" (connect/disconnect)
                for (auto key : { "from", "to" })
                {
                    auto id = po->getProperty (key).toString();

                    if (id.startsWithChar ('t') && id.substring (1).containsOnly ("0123456789") && id.length() > 1)
                    {
                        auto old = id.substring (1).getIntValue();

                        if (old < p.trackMap.size())
                            po->setProperty (key, "t" + juce::String (p.trackMap[old]));
                    }
                }

                // Automation targets name tracks as "t<i>.volume" or
                // "edge:t<i>>…" (setAutomation/clearAutomation)
                if (po->hasProperty ("param"))
                {
                    auto param = po->getProperty ("param").toString();
                    auto prefix = param.startsWith ("edge:") ? juce::String ("edge:") : juce::String();
                    auto rest = param.substring (prefix.length());
                    auto num = rest.substring (1).initialSectionContainingOnly ("0123456789");
                    auto tail = rest.substring (1 + num.length());

                    if (rest.startsWithChar ('t') && num.isNotEmpty() && (tail.startsWithChar ('.') || tail.startsWithChar ('>'))
                        && num.getIntValue() < p.trackMap.size())
                        po->setProperty ("param", prefix + "t" + juce::String (p.trackMap[num.getIntValue()]) + tail);
                }

                // createGroup names its tracks as a list
                if (auto* list = po->getProperty ("tracks").getArray())
                    for (auto& v : *list)
                        if (auto old = (int) (double) v; old >= 0 && old < p.trackMap.size())
                            v = p.trackMap[old];

                if (! po->hasProperty ("track"))
                    continue;

                auto old = (int) (double) po->getProperty ("track");

                if (old < 0 || old >= p.trackMap.size())
                    continue;

                auto now = p.trackMap[old];

                if (a.kind == "select" && now < 0)
                    node.actions.remove (i);
                else
                    po->setProperty ("track", now);
            }
        }

        juce::File editFileOf (const TreeState& t, const TreeNode& n)
        {
            return t.projectDir.getChildFile (n.file);
        }

        // ---- Warp and clip FX files (2026-10-26) ----
        // until 2026-10-30 warpClip rendered media/<name>-warp<n>.wav on every
        // change (since real-time warp no file; old projects still have them,
        // playWarpSources takes them off the clip on load), processClip
        // media/<Clip>-fx<n>.wav per step (undo needs the old ones), correctPitch
        // media/<Clip>-pitch<n>.wav per change (2026-12-11; its source,
        // DAWDPITCH source, is a reference like any other), repairClip
        // media/<Clip>-repair<n>.wav the same way (DAWDREPAIR source). A
        // file that a clip FX original points to (DAWDFX: source, ORIGINAL)
        // is a reference like any other. One goes if its file name no longer
        // appears in any string after compacting: staying edit files (nodes,
        // base snapshots, any other *tracktionedit* in the project folder),
        // trimmed edits without their falling material, tree.json. The
        // undo history does not count: treeCompact deletes it (clearsUndo),
        // as well as the undoDelete tokens (loadNodeEdit). Substring matches and
        // unreadable files (searched raw) hold a file in case of doubt.
        bool isRenderedFile (const juce::File& f)
        {
            const auto stem = f.getFileNameWithoutExtension().trimCharactersAtEnd ("0123456789");
            return f.hasFileExtension ("wav") && (stem.endsWith ("-warp") || stem.endsWith ("-fx") || stem.endsWith ("-pitch") || stem.endsWith ("-repair"));
        }

        struct FileRefs
        {
            juce::StringArray unused;   // file names without a reference (so far)

            void see (const juce::String& s)
            {
                for (int i = unused.size(); --i >= 0;)
                    if (s.contains (unused[i]))
                        unused.remove (i);
            }

            void see (const juce::ValueTree& v, const juce::Array<juce::ValueTree>& skip)
            {
                if (unused.isEmpty() || skip.contains (v))
                    return;

                for (int i = 0; i < v.getNumProperties(); ++i)
                    see (v.getProperty (v.getPropertyName (i)).toString());

                for (int i = 0; i < v.getNumChildren(); ++i)
                    see (v.getChild (i), skip);
            }

            void see (const juce::XmlElement& x)
            {
                if (x.isTextElement())
                    see (x.getText());

                for (int i = 0; i < x.getNumAttributes(); ++i)
                    see (x.getAttributeValue (i));

                for (auto* c = x.getFirstChildElement(); c != nullptr && ! unused.isEmpty(); c = c->getNextElement())
                    see (*c);
            }

            void see (const juce::var& v)
            {
                if (auto* a = v.getArray())
                    for (auto& e : *a)
                        see (e);
                else if (auto* o = v.getDynamicObject())
                    for (auto& p : o->getProperties())
                        see (p.value);
                else
                    see (v.toString());
            }

            void seeFile (const juce::File& f, bool json)
            {
                if (unused.isEmpty() || ! f.existsAsFile())
                    return;

                if (json)
                {
                    auto v = juce::JSON::parse (f);

                    if (! v.isVoid())
                        return see (v);
                }
                else if (auto xml = juce::parseXML (f))
                {
                    return see (*xml);
                }

                see (f.loadFileAsString());
            }
        };

        std::unique_ptr<te::Edit> loadOther (DawdContext& ctx, const juce::File& f)
        {
            auto edit = te::loadEditFromFile (*ctx.engine, f);

            if (edit != nullptr)
            {
                edit->editFileRetriever = [f] { return f; };
                ensureRouting (*edit);
                applySectionTempos (*edit);
            }

            return edit;
        }

        // Compute the plan; work gets the edit and the prune plan for each
        // node to trim (the edit of the current node is ctx.edit)
        struct Plan
        {
            juce::Array<int> removeNodes;
            juce::var json;
            juce::String token;
        };

        template <typename Fn>
        Plan buildPlan (DawdContext& ctx, Fn&& work)
        {
            auto& t = *ctx.tree;
            Plan plan;
            auto kept = keptNodes (t);
            juce::Array<juce::var> removed, pruned;

            for (auto& n : t.nodes)
                if (! kept.contains (n.id))
                {
                    plan.removeNodes.add (n.id);
                    auto o = new juce::DynamicObject();
                    o->setProperty ("node", n.id);
                    o->setProperty ("label", n.label);
                    removed.add (juce::var (o));
                }

            FileRefs refs;

            for (auto& f : t.projectDir.getChildFile ("media").findChildFiles (juce::File::findFiles, false, "*.wav"))
                if (isRenderedFile (f))
                    refs.unused.add (f.getFileName());

            juce::StringArray skipFiles;   // falling nodes, trimmed edits (from the state)

            for (auto id : plan.removeNodes)
            {
                skipFiles.add ("node-" + juce::String (id) + ".tracktionedit");
                skipFiles.add ("node-" + juce::String (id) + ".base.tracktionedit");
            }

            for (auto& n : t.nodes)
            {
                if (! kept.contains (n.id) || n.favorite || ! n.hasFavorites())
                    continue;

                std::unique_ptr<te::Edit> other;
                te::Edit* edit = ctx.edit.get();

                if (n.id != t.current)
                {
                    other = loadOther (ctx, editFileOf (t, n));
                    edit = other.get();
                }

                if (edit == nullptr)
                    continue;

                auto p = planPrune (*edit, n);

                if (p.clips.isEmpty() && p.sections.isEmpty() && p.tracks.isEmpty())
                    continue;

                // References of the trimmed state, before cutting
                juce::Array<juce::ValueTree> dropped;

                for (auto* clip : p.clips)
                    dropped.add (clip->state);

                edit->flushState();
                refs.see (edit->state, dropped);
                skipFiles.add (editFileOf (t, n).getFileName());

                pruned.add (pruneToVar (p, *edit, n));
                work (n, *edit, p);
            }

            for (auto& f : t.projectDir.findChildFiles (juce::File::findFiles, false, "*tracktionedit*"))
                if (! skipFiles.contains (f.getFileName()))
                    refs.seeFile (f, false);

            refs.seeFile (t.projectDir.getChildFile ("tree.json"), true);
            refs.unused.sort (false);
            juce::Array<juce::var> files;

            for (auto& name : refs.unused)
                files.add ("media/" + name);

            auto o = new juce::DynamicObject();
            o->setProperty ("removeNodes", removed);
            o->setProperty ("pruneNodes", pruned);
            o->setProperty ("removeFiles", files);
            plan.json = juce::var (o);
            plan.token = juce::String::toHexString (juce::JSON::toString (plan.json, true).hashCode64());
            return plan;
        }

        bool anyFavorites (const TreeState& t)
        {
            for (auto& n : t.nodes)
                if (n.favorite || n.hasFavorites())
                    return true;

            return false;
        }
    }

    juce::var opTreeCompactPreview (DawdContext& ctx, const juce::var&)
    {
        if (! anyFavorites (*ctx.tree))
            return resultObj (false, { { "error", juce::String::fromUTF8 ("no favorites — nothing to keep") } });

        saveCurrentEdit (ctx);
        auto plan = buildPlan (ctx, [] (const TreeNode&, te::Edit&, const NodePrune&) {});

        return resultObj (true, { { "plan", plan.token },
                                  { "removeNodes", plan.json["removeNodes"] },
                                  { "pruneNodes", plan.json["pruneNodes"] },
                                  { "removeFiles", plan.json["removeFiles"] } });
    }

    juce::var opTreeCompact (DawdContext& ctx, const juce::var& cmd)
    {
        auto& t = *ctx.tree;
        auto token = cmd.getProperty ("plan", {}).toString();

        if (token.isEmpty())
            return resultObj (false, { { "error", juce::String::fromUTF8 ("no plan — run treeCompactPreview first") } });

        if (! anyFavorites (t))
            return resultObj (false, { { "error", juce::String::fromUTF8 ("no favorites — nothing to keep") } });

        saveCurrentEdit (ctx);

        // Check first, then cut: the plan must equal the dry run
        if (buildPlan (ctx, [] (const TreeNode&, te::Edit&, const NodePrune&) {}).token != token)
            return resultObj (false, { { "error", juce::String::fromUTF8 ("plan changed — run treeCompactPreview again") } });

        ctx.edit->getTransport().stop (false, false);

        auto plan = buildPlan (ctx, [&] (const TreeNode& n, te::Edit& edit, const NodePrune& p)
        {
            juce::StringArray droppedSections;

            for (auto* sec : p.sections)
                droppedSections.add (sec->getName());

            applyPrune (edit, p);
            renewSongVersion (edit);
            te::EditFileOperations (edit).save (false, true, false);
            remapActions (*t.find (n.id), p, droppedSections);
        });

        for (auto id : plan.removeNodes)
        {
            t.projectDir.getChildFile ("node-" + juce::String (id) + ".tracktionedit").deleteFile();
            t.projectDir.getChildFile ("node-" + juce::String (id) + ".base.tracktionedit").deleteFile();
        }

        // If the current node goes away, continue at the next staying
        // ancestor (the seed always stays)
        if (plan.removeNodes.contains (t.current))
        {
            auto* cur = t.find (t.current);

            while (cur != nullptr && plan.removeNodes.contains (cur->id))
                cur = t.find (cur->parent);

            t.current = cur != nullptr ? cur->id : t.root;
        }

        for (int i = t.nodes.size(); --i >= 0;)
            if (plan.removeNodes.contains (t.nodes.getUnchecked (i).id))
                t.nodes.remove (i);

        loadNodeEdit (ctx, editFileOf (t, *t.find (t.current)));

        if (! t.save())
            return resultObj (false, { { "error", "cannot write tree.json" } });

        // Warp and FX files without a reference last: the tree stands, nothing points to them anymore
        if (auto* files = plan.json["removeFiles"].getArray())
            for (auto& f : *files)
                t.projectDir.getChildFile (f.toString()).deleteFile();

        return resultObj (true, { { "node", t.current },
                                  { "removeNodes", plan.json["removeNodes"] },
                                  { "pruneNodes", plan.json["pruneNodes"] },
                                  { "removeFiles", plan.json["removeFiles"] } });
    }
}
