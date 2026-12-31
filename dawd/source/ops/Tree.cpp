#include "Ops.h"
#include "../Origins.h"
#include "../Undo.h"
#include "../EngineHelpers.h"
#include <optional>

// Song tree: seed, variants, checkout, reset, status. Guards (no tree /
// no tree / no edit / recording in progress) are checked by the dispatcher.
namespace dawd
{
    // "no such node" stays the beginning (API contract); if an undo removed
    // the node, the reason follows (field test 1j/1n: treeNote on
    // an auto-node that was undone away)
    juce::var noSuchNode (DawdContext& ctx, int node, juce::String text = "no such node")
    {
        if (auto why = removedByUndo (ctx, node); why.isNotEmpty())
            text << juce::String::fromUTF8 (" — ") << why;

        return resultObj (false, { { "error", text } });
    }

    // treeOpen/treeSeed with a song open: error as before, with keepOpen
    // the running song is parked (several open projects, Projects.cpp)
    juce::String keepOpenCheck (DawdContext& ctx, const juce::var& cmd, const juce::File& dir)
    {
        if (! ctx.tree)
            return {};

        if (! (bool) cmd.getProperty ("keepOpen", false))
            return "tree already open: " + ctx.tree->projectDir.getFullPathName() + " (treeClose first)";

        bool open = dir == ctx.tree->projectDir;

        for (auto& p : ctx.parked)
            open = open || (p.tree && p.tree->projectDir == dir);

        if (open)
            return "project already open: " + dir.getFullPathName() + " (switchProject)";

        return {};
    }

    // compact: per node without actions, the note shortened (field test 1f:
    // 66 nodes, ~50,000 characters did not reach the agent); node: only
    // this node, in full
    juce::var opTreeState (DawdContext& ctx, const juce::var& cmd)
    {
        auto v = ctx.tree->toVar();
        auto* o = v.getDynamicObject();
        o->setProperty ("ok", true);
        o->setProperty ("projectDir", ctx.tree->projectDir.getFullPathName());

        const bool compact = (bool) cmd.getProperty ("compact", false);
        const bool one = cmd.hasProperty ("node");
        const int want = (int) cmd.getProperty ("node", -1);

        if (! compact && ! one)
            return v;

        juce::Array<juce::var> kept;

        for (auto& n : *o->getProperty ("nodes").getArray())
        {
            if (one && (int) n.getProperty ("id", -1) != want)
                continue;

            if (compact && ! one)
            {
                auto* no = n.getDynamicObject();
                no->setProperty ("actionCount", no->getProperty ("actions").size());

                for (auto key : { "actions", "actionFile", "file", "created", "noteUpdated", "takeType", "takeSection", "takeTrack" })
                    no->removeProperty (key);

                if (auto note = no->getProperty ("note").toString(); note.length() > 120)
                    no->setProperty ("note", note.substring (0, 117) + juce::String::fromUTF8 ("…"));
            }

            kept.add (n);
        }

        if (one && kept.isEmpty())
            return noSuchNode (ctx, want, "no such node: " + juce::String (want));

        o->setProperty ("nodes", kept);
        return v;
    }

    // Undo / redo the last step (Undo.h); steps = several
    juce::var undoRedo (DawdContext& ctx, const juce::var& cmd, bool undo)
    {
        auto steps = juce::jlimit (1, maxUndoSteps, (int) (double) cmd.getProperty ("steps", 1.0));
        juce::Array<juce::var> ops, removedNotes;
        juce::StringArray noted;
        juce::String error;

        for (int i = 0; i < steps; ++i)
        {
            juce::String op;
            TreeNode removed;
            error = undo ? undoLast (ctx, op, &removed) : redoLast (ctx, op);

            if (error.isNotEmpty())
                break;

            ops.add (op);

            // The undo took an auto-node with its note; say so, otherwise
            // the agent looks for the note (field test 1j point 12, 1n finding 10)
            if (removed.id > 0 && removed.note.isNotEmpty())
            {
                auto note = removed.note.length() > 120 ? removed.note.substring (0, 117) + juce::String::fromUTF8 ("…") : removed.note;
                auto o = new juce::DynamicObject();
                o->setProperty ("node", removed.id);
                o->setProperty ("label", removed.label);
                o->setProperty ("note", note);
                removedNotes.add (juce::var (o));
                noted.add (juce::String (removed.id));
            }
        }

        if (ops.isEmpty())
            return resultObj (false, { { "error", error } });

        auto r = resultObj (true, { { undo ? "undone" : "redone", ops }, { "node", ctx.tree->current },
                                    { "undo", undoInfo (ctx) } });

        if (error.isNotEmpty())
            r.getDynamicObject()->setProperty ("stopped", error);

        if (! removedNotes.isEmpty())
        {
            r.getDynamicObject()->setProperty ("removedNotes", removedNotes);
            r.getDynamicObject()->setProperty ("warning", "undo removed node " + noted.joinIntoString (", ")
                + juce::String::fromUTF8 (" (auto-branch) with its note — redo brings node and note back; a new op drops redo and the note with it"));
        }

        return r;
    }

    juce::var opUndo (DawdContext& ctx, const juce::var& cmd) { return undoRedo (ctx, cmd, true); }
    juce::var opRedo (DawdContext& ctx, const juce::var& cmd) { return undoRedo (ctx, cmd, false); }

    // Project settings of the tree: autoBranch (new node on a
    // change of kind). Without parameters read only.
    juce::var opTreeSettings (DawdContext& ctx, const juce::var& cmd)
    {
        auto& t = *ctx.tree;

        if (cmd.hasProperty ("autoBranch"))
        {
            t.autoBranch = (bool) cmd.getProperty ("autoBranch", true);

            if (! t.save())
                return resultObj (false, { { "error", "cannot write tree.json" } });
        }

        return resultObj (true, { { "autoBranch", t.autoBranch } });
    }

    namespace
    {
        // Empty edit for a new node (seed, bounce) as ctx.edit, bound to
        // its file, with routing. Without a track; tracks come from
        // recording (the numAudioTracks default is 1). false if it
        // cannot be created.
        bool newEmptyEdit (DawdContext& ctx, const juce::File& editFile)
        {
            auto id = te::ProjectItemID::createNewID (te::ProjectID{});
            ctx.recordedTakes.clear();
            ctx.deletedClips.clear();
            ctx.edit = te::Edit::createEdit (te::Edit::Options
                                             {
                                                 *ctx.engine,
                                                 te::loadEditFromFile (*ctx.engine, {}, id),
                                                 id,
                                                 te::Edit::forEditing,
                                                 nullptr,
                                                 te::Edit::getDefaultNumUndoLevels(),
                                                 [editFile] { return editFile; },
                                                 {},
                                                 0
                                             });
            bindEditResolver (ctx, editFile);

            if (ctx.edit == nullptr)
                return false;

            ensureRouting (*ctx.edit);
            return true;
        }
    }

    juce::var opTreeSeed (DawdContext& ctx, const juce::var& cmd)
    {
        auto dir = juce::File (cmd.getProperty ("dir", {}).toString());

        if (auto err = keepOpenCheck (ctx, cmd, dir); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (dir.getFullPathName().isEmpty())
            return resultObj (false, { { "error", "no dir" } });

        if (TreeState::treeFile (dir).existsAsFile())
            return resultObj (false, { { "error", "dir already has a tree: " + dir.getFullPathName() } });

        if (! dir.createDirectory().wasOk())
            return resultObj (false, { { "error", "cannot create dir: " + dir.getFullPathName() } });

        auto editFile = dir.getChildFile ("node-1.tracktionedit");

        TreeNode node;
        node.id = 1;
        node.parent = 0;
        node.label = cmd.getProperty ("label", "seed").toString();
        node.file = editFile.getFileName();
        node.created = juce::Time::getCurrentTime().toISO8601 (true);

        TreeState t;
        t.projectDir = dir;
        t.root = 1;
        t.current = 1;
        t.nextId = 2;
        t.nodes.add (node);

        // First of all the tree on disk: in a folder without write access the
        // seed fails here and the running song is not touched
        if (! t.save())
            return resultObj (false, { { "error", "cannot write in dir: " + dir.getFullPathName() } });

        const bool parked = ctx.tree.has_value();
        parkActiveProject (ctx);   // keepOpen: the running song stays open

        // A failure from here on: no half song, the parked one comes back
        auto giveUp = [&] (const juce::String& error)
        {
            ctx.edit = nullptr;
            TreeState::treeFile (dir).deleteFile();

            if (parked)
                activateParked (ctx, (int) ctx.parked.size() - 1);

            return resultObj (false, { { "error", error } });
        };

        if (! newEmptyEdit (ctx, editFile))
            return giveUp ("cannot create edit");

        juce::String seedError;

        if (auto seedFile = cmd.getProperty ("file", {}).toString(); seedFile.isNotEmpty())
        {
            saveCurrentEdit (ctx);   // clip path relative to the existing file (like bounceNode)
            ctx.edit->ensureNumberOfAudioTracks (1);
            double seedLen = 0.0;
            seedError = insertAudioClip (ctx, 0, juce::File (seedFile), 0.0, &seedLen);

            // Seed audio needs a section (record/insert require
            // a section): first section over the file length
            if (seedError.isEmpty() && seedLen > 0.0)
                insertSection (*ctx.edit, "Seed", 0.0, seedLen, nextSectionColour (*ctx.edit));
        }

        // Without a seed file: automatically the first section with default length;
        // the song starts with it, record/insert require a section
        if (sortedSections (*ctx.edit).empty())
            insertSection (*ctx.edit, nextSectionName (*ctx.edit), 0.0, defaultSectionLength,
                           nextSectionColour (*ctx.edit));

        saveCurrentEdit (ctx);

        if (! editFile.existsAsFile() || ! editFile.copyFileTo (dir.getChildFile ("node-1.base.tracktionedit")))
            return giveUp ("cannot write in dir: " + dir.getFullPathName());

        ctx.tree = std::move (t);
        ctx.playCursor = -1;
        interfaceProjectChanged (ctx);   // interface mix of the project onto the device
        audioProjectChanged (ctx);       // rate and bit depth of the song

        return resultObj (true, { { "node", 1 }, { "dir", dir.getFullPathName() },
                                  { "seedError", seedError } });
    }

    juce::var opTreeOpen (DawdContext& ctx, const juce::var& cmd)
    {
        auto dir = juce::File (cmd.getProperty ("dir", {}).toString());

        if (auto err = keepOpenCheck (ctx, cmd, dir); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        TreeState t;

        if (dir.getFullPathName().isEmpty() || ! TreeState::load (t, dir))
            return resultObj (false, { { "error", "no tree in dir: " + dir.getFullPathName() } });

        auto node = t.find (t.current);

        if (node == nullptr)
            return resultObj (false, { { "error", "current node missing in tree" } });

        auto editFile = t.projectDir.getChildFile (node->file);

        if (! editFile.existsAsFile())
            return resultObj (false, { { "error", "edit file missing: " + editFile.getFullPathName() } });

        parkActiveProject (ctx);   // keepOpen: the running song stays open
        loadNodeEdit (ctx, editFile, false);   // another song: no listening state from the last one
        ctx.tree = std::move (t);
        ctx.playCursor = -1;
        interfaceProjectChanged (ctx);   // interface mix of the project onto the device
        audioProjectChanged (ctx);       // rate and bit depth of the song
        auto result = resultObj (true, { { "node", ctx.tree->current },
                                         { "dir", ctx.tree->projectDir.getFullPathName() } });

        // Missing media files: the project loads anyway, the clips are
        // marked in state, render and analysis refuse with an error
        if (ctx.edit != nullptr)
            if (auto missing = missingMedia (*ctx.edit); ! missing.isEmpty())
                result.getDynamicObject()->setProperty ("missingFiles", missingMediaList (missing));

        return result;
    }

    juce::var opTreeClose (DawdContext& ctx, const juce::var& cmd)
    {
        // Project change: the current node stays saved, the tree state
        // (tree.json) stays on disk; treeOpen brings it back.
        saveCurrentEdit (ctx);

        if (auto error = closeLosesChanges (ctx, cmd); error.isNotEmpty())
            return resultObj (false, { { "error", error } });

        disarmRecording (ctx);
        ctx.edit = nullptr;
        ctx.recordedTakes.clear();
        ctx.deletedClips.clear();
        ctx.tree.reset();
        ctx.playCursor = -1;
        ctx.monitorOn = false;
        clearUndo (ctx);

        // Several open projects: the one parked last becomes active
        // (not inside a command for a parked project — that one only closes)
        if (! ctx.parked.empty() && ctx.addressDepth == 0)
        {
            activateParked (ctx, (int) ctx.parked.size() - 1);
            return resultObj (true, { { "closed", true }, { "active", ctx.tree->projectDir.getFullPathName() } });
        }

        if (ctx.addressDepth == 0)
        {
            interfaceProjectChanged (ctx);
            audioProjectChanged (ctx);
        }

        return resultObj (true, { { "closed", true } });
    }

    juce::var opTreeBranch (DawdContext& ctx, const juce::var& cmd)
    {
        auto& t = *ctx.tree;
        auto parentId = (int) (double) cmd.getProperty ("node", (double) t.current);
        auto parent = t.find (parentId);

        if (parent == nullptr)
            return noSuchNode (ctx, parentId);

        if (parent->status == "terminated")
            return resultObj (false, { { "error", "node is terminated" } });

        if (! parent->isActed())
            return resultObj (false, { { "error", juce::String::fromUTF8 ("no action at this node yet — act first, then branch") } });

        saveCurrentEdit (ctx);

        auto id = t.nextId++;
        auto editFile = t.projectDir.getChildFile ("node-" + juce::String (id) + ".tracktionedit");

        if (! t.projectDir.getChildFile (parent->file).copyFileTo (editFile))
            return resultObj (false, { { "error", "cannot copy edit file" } });

        editFile.copyFileTo (t.projectDir.getChildFile (
            "node-" + juce::String (id) + ".base.tracktionedit"));

        loadNodeEdit (ctx, editFile);

        // parent points into t.nodes; after add() the array may have moved,
        // so save the id beforehand
        auto parentNodeId = parent->id;
        auto label = cmd.getProperty ("label", {}).toString();
        TreeNode child;
        child.id = id;
        child.parent = parentNodeId;
        child.label = label.isEmpty() ? "Variant " + juce::String (id) : label;
        child.file = editFile.getFileName();
        child.created = juce::Time::getCurrentTime().toISO8601 (true);
        t.nodes.add (child);
        t.current = id;

        if (! t.save())
            return resultObj (false, { { "error", "cannot write tree.json" } });

        return resultObj (true, { { "node", id }, { "parent", parentNodeId } });
    }

    // Node bounce as a branch seed: render the mix of a node (whole or one
    // section, with tail) as a 32-bit float WAV into bounces/ and
    // make a new child node of the node from it, like a seed: one
    // audio track "Bounce" with the file from 0, plus the sections of the node
    // with names, colours, tempo and time signature (one section: moved to the front,
    // with its effective tempo; if it glides by a ramp, the
    // following section comes along as the target) and the markers in it. Tracks, modules and master chain stay
    // behind; they are inside the audio. The new node carries the
    // collect action bounceNode {node, section?, tail?} with the file (acted:
    // branching further works at once). No undo step: like treeBranch a
    // tree step, back via treeDelete. Not in actionKindOf: the op
    // creates its node itself, an auto-branch before it would be one node too many.
    juce::var opBounceNode (DawdContext& ctx, const juce::var& cmd)
    {
        auto& t = *ctx.tree;
        const int srcId = (int) (double) cmd.getProperty ("node", (double) t.current);
        auto* src = t.find (srcId);

        if (src == nullptr)
            return noSuchNode (ctx, srcId);

        if (src->status == "terminated")
            return resultObj (false, { { "error", "node is terminated" } });

        const auto section = cmd.getProperty ("section", {}).toString();
        const auto tail = (double) cmd.getProperty ("tail", 0.0);

        if (tail < 0.0 || tail > 30.0)
            return resultObj (false, { { "error", "tail must be 0..30 s" } });

        // state on disk = the one that was heard (also for the switch below)
        saveCurrentEdit (ctx);

        std::unique_ptr<te::Edit> other;
        te::Edit* edit = ctx.edit.get();

        if (srcId != t.current)
        {
            other = loadEditForRender (ctx, t.projectDir.getChildFile (src->file));

            if (other == nullptr)
                return resultObj (false, { { "error", "cannot load node " + juce::String (srcId) } });

            edit = other.get();
        }

        // sections of the node (before the render: the range is fixed after it)
        struct Sec { juce::String name; double start, end; juce::Colour colour; SectionTempo tempo; };
        std::vector<Sec> secs;
        std::optional<Sec> rampTarget;   // partial bounce of a ramp: the section whose tempo it glides to
        {
            auto sorted = sortedSections (*edit);
            auto tempos = sectionTempos (*edit);

            for (size_t i = 0; i < sorted.size(); ++i)
                if (section.isEmpty() || sorted[i]->getName() == section)
                {
                    secs.push_back ({ sorted[i]->getName(), sorted[i]->getPosition().getStart().inSeconds(),
                                      sorted[i]->getPosition().getEnd().inSeconds(), sorted[i]->getColour(), tempos[i] });

                    if (section.isNotEmpty() && tempos[i].ramps() && i + 1 < sorted.size())
                        rampTarget = Sec { sorted[i + 1]->getName(), sorted[i + 1]->getPosition().getStart().inSeconds(),
                                           sorted[i + 1]->getPosition().getEnd().inSeconds(), sorted[i + 1]->getColour(),
                                           tempos[i + 1] };
                }
        }

        if (section.isNotEmpty() && secs.empty())
            return resultObj (false, { { "error", "node " + juce::String (srcId) + " has no section " + section } });

        // Markers of the range (2026-10-25): whole bounce all,
        // partial bounce only those in the section; in the new node moved
        // by the offset
        std::vector<Marker> marks;

        for (auto& m : sortedMarkers (*edit))
            if (m.time >= secs.front().start - 0.001 && (section.isEmpty() || m.time < secs.back().end - 0.001))
                marks.push_back (m);

        auto video = videoCopy (*edit);

        const int id = t.nextId;
        auto bounce = t.projectDir.getChildFile ("bounces").getChildFile ("node-" + juce::String (id) + ".wav");
        auto opts = new juce::DynamicObject();
        opts->setProperty ("format", "wav");
        opts->setProperty ("bitDepth", 32);
        opts->setProperty ("sampleRate", freezeSampleRate (ctx));
        opts->setProperty ("force", true);   // a silent node is also a state

        if (section.isNotEmpty())
            opts->setProperty ("section", section);

        if (tail > 0.0)
            opts->setProperty ("tail", tail);

        ctx.load.setPhase ("bounce");
        auto rendered = renderEditMix (ctx, *edit, juce::var (opts), bounce);

        if (! (bool) rendered.getProperty ("ok", false))
            return rendered;

        // Licence block: the bounce comes from all material in the range
        recordOrigins (bounce, soundingOrigins (*edit, secs.front().start, secs.back().end + tail, -1));

        other.reset();

        // New node: empty edit with the file and the sections
        t.nextId = id + 1;
        auto editFile = t.projectDir.getChildFile ("node-" + juce::String (id) + ".tracktionedit");

        if (! newEmptyEdit (ctx, editFile))
            return resultObj (false, { { "error", "cannot create edit" } });

        // Write the file first: the engine builds the clip path relative to
        // the edit file; if it is missing, it counts as a folder ("../bounces/…"), and
        // on loading the path points one level too high
        saveCurrentEdit (ctx);
        ctx.edit->ensureNumberOfAudioTracks (1);

        if (auto err = insertAudioClip (ctx, 0, bounce, 0.0); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        userTracks (*ctx.edit)[0]->setName ("Bounce");
        const double offset = secs.front().start;

        for (size_t i = 0; i < secs.size(); ++i)
            if (auto* m = insertSection (*ctx.edit, secs[i].name, secs[i].start - offset, secs[i].end - offset, secs[i].colour))
            {
                // Own values stay own, inherited ones inherited; the first
                // section of a partial bounce no longer has its predecessor
                const auto& tp = secs[i].tempo;
                const bool first = i == 0 && offset > 0.0;
                setSectionTempo (*m, tp.bpmSet || first ? juce::var (tp.bpm) : juce::var (0.0),
                                 tp.sigSet || first ? juce::var (tp.timeSig()) : juce::var (juce::String()));

                // Tempo ramp: the audio glides, the grid should glide along
                if (tp.ramp)
                    setSectionRamp (*m, true);
            }

        // Partial bounce of a ramp section: without a following section the
        // ramp would have no target (the audio glides, the grid does not). The
        // following section comes along as the target (name, colour, tempo/time signature) and
        // covers the tail (which is its start) in whole bars, at least
        // one bar.
        juce::var rampTargetRes;

        if (rampTarget)
        {
            const auto& tp = rampTarget->tempo;
            const double start = secs.back().end - offset;
            const int bars = juce::jmax (1, (int) std::ceil (tail / tp.barSeconds() - 1.0e-6));

            if (auto* m = insertSection (*ctx.edit, rampTarget->name, start, start + bars * tp.barSeconds(), rampTarget->colour))
            {
                setSectionTempo (*m, juce::var (tp.bpm), juce::var (tp.timeSig()));
                secs.push_back (*rampTarget);
                rampTargetRes = juce::var (new juce::DynamicObject());
                rampTargetRes.getDynamicObject()->setProperty ("name", rampTarget->name);
                rampTargetRes.getDynamicObject()->setProperty ("bars", bars);
            }
        }

        for (auto& m : marks)
            addMarker (*ctx.edit, m.name, juce::jmax (0.0, m.time - offset));

        putVideo (*ctx.edit, video, -offset);   // the picture stays on the same material

        applySectionTempos (*ctx.edit);
        const auto autoSec = autoSection (*ctx.edit);   // tail after the last section
        saveCurrentEdit (ctx);
        editFile.copyFileTo (t.projectDir.getChildFile ("node-" + juce::String (id) + ".base.tracktionedit"));

        auto label = cmd.getProperty ("label", {}).toString();
        TreeNode child;
        child.id = id;
        child.parent = srcId;
        child.label = label.isNotEmpty() ? label : src->label + " (bounce)";
        child.file = editFile.getFileName();
        child.created = juce::Time::getCurrentTime().toISO8601 (true);
        t.nodes.add (child);
        t.current = id;

        auto params = new juce::DynamicObject();
        params->setProperty ("node", srcId);

        if (section.isNotEmpty())
            params->setProperty ("section", section);

        if (tail > 0.0)
            params->setProperty ("tail", tail);

        recordNodeAction (ctx, "collect", "bounceNode", juce::var (params), bounce.getFullPathName());
        recordAutoSection (ctx, autoSec);
        saveCurrentEdit (ctx);

        if (! t.save())
            return resultObj (false, { { "error", "cannot write tree.json" } });

        auto res = resultObj (true, { { "node", id }, { "parent", srcId }, { "label", child.label },
                                      { "file", bounce.getFullPathName() },
                                      { "sampleRate", rendered.getProperty ("sampleRate", {}) },
                                      { "length", (double) rendered.getProperty ("end", 0.0) - (double) rendered.getProperty ("start", 0.0) },
                                      { "sections", (int) secs.size() }, { "markers", (int) marks.size() } });

        if (! autoSec.isVoid())
            res.getDynamicObject()->setProperty ("autoSection", autoSec);

        if (! rampTargetRes.isVoid())
            res.getDynamicObject()->setProperty ("rampTarget", rampTargetRes);

        return res;
    }

    juce::var opTreeCheckout (DawdContext& ctx, const juce::var& cmd)
    {
        auto& t = *ctx.tree;
        auto nodeId = (int) (double) cmd.getProperty ("node", 0.0);
        auto node = t.find (nodeId);

        if (node == nullptr)
            return noSuchNode (ctx, nodeId);

        if (node->status == "terminated")
            return resultObj (false, { { "error", "node is terminated" } });

        auto editFile = t.projectDir.getChildFile (node->file);

        if (! editFile.existsAsFile())
            return resultObj (false, { { "error", "edit file missing: " + editFile.getFullPathName() } });

        saveCurrentEdit (ctx);

        // The other node replaces the edit: changes that are not on disk would be gone
        if (t.unsaved)
            if (auto why = notSaved (t); why.isNotEmpty())
                return resultObj (false, { { "error", why } });

        loadNodeEdit (ctx, editFile);
        t.current = nodeId;

        // A song without write access can still be looked at (notSaved in the reply)
        if (notSaved (t).isEmpty() && ! t.save())
            return resultObj (false, { { "error", "cannot write tree.json" } });

        return resultObj (true, { { "node", nodeId }, { "label", node->label } });
    }

    juce::var opTreeReset (DawdContext& ctx, const juce::var& cmd)
    {
        auto& t = *ctx.tree;
        auto nodeId = (int) (double) cmd.getProperty ("node", t.current);
        auto node = t.find (nodeId);

        if (node == nullptr)
            return noSuchNode (ctx, nodeId);

        auto baseFile = t.projectDir.getChildFile (
            "node-" + juce::String (nodeId) + ".base.tracktionedit");

        // Child nodes inherit the state of this node; if work hangs on them,
        // the reset of this node would be a contradiction.
        for (auto& n : t.nodes)
            if (n.isActed() && n.id != nodeId && isAncestorOf (t, nodeId, n.id))
                return resultObj (false, { { "error", "nodes below have actions and depend on this node" } });

        if (! baseFile.existsAsFile())
            return resultObj (false, { { "error", "no base snapshot for node " + juce::String (nodeId) } });

        auto editFile = t.projectDir.getChildFile (node->file);

        if (! baseFile.copyFileTo (editFile))
            return resultObj (false, { { "error", "cannot restore base snapshot" } });

        if (nodeId == t.current)
            loadNodeEdit (ctx, editFile);

        // Reset clears the actions; acted and take data go away with them
        node->actions.clear();

        if (! t.save())
            return resultObj (false, { { "error", "cannot write tree.json" } });

        return resultObj (true, { { "node", nodeId }, { "note", "node reset to base snapshot" } });
    }

    juce::var opTreeDelete (DawdContext& ctx, const juce::var& cmd)
    {
        auto& t = *ctx.tree;
        auto nodeId = (int) (double) cmd.getProperty ("node", 0.0);
        auto node = t.find (nodeId);

        if (node == nullptr)
            return noSuchNode (ctx, nodeId);

        if (nodeId == t.root)
            return resultObj (false, { { "error", "cannot delete the seed" } });

        // Collect the subtree (node + all descendants)
        juce::Array<int> subtree;
        subtree.add (nodeId);

        bool changed = true;

        while (changed)
        {
            changed = false;

            for (auto& n : t.nodes)
                if (! subtree.contains (n.id) && subtree.contains (n.parent))
                {
                    subtree.add (n.id);
                    changed = true;
                }
        }

        for (auto id : subtree)
        {
            auto* n = t.find (id);

            if (n->isActed())
                return resultObj (false, { { "error", juce::String::fromUTF8 ("node has actions — terminate it instead") } });

            if (n->favorite)
                return resultObj (false, { { "error", "node is a favorite" } });
        }

        // Save the parent ID before removing; the node pointer then
        // points into freed array memory
        auto fallbackParent = node->parent;

        for (auto id : subtree)
        {
            t.projectDir.getChildFile ("node-" + juce::String (id) + ".tracktionedit").deleteFile();
            t.projectDir.getChildFile ("node-" + juce::String (id) + ".base.tracktionedit").deleteFile();
        }

        for (int i = t.nodes.size(); --i >= 0;)
            if (subtree.contains (t.nodes.getUnchecked (i).id))
                t.nodes.remove (i);

        // If the current node fell into the deleted subtree, continue at the parent
        if (subtree.contains (t.current))
        {
            t.current = fallbackParent;
            auto parentFile = t.projectDir.getChildFile (t.find (t.current)->file);
            loadNodeEdit (ctx, parentFile);
        }

        if (! t.save())
            return resultObj (false, { { "error", "cannot write tree.json" } });

        return resultObj (true, { { "node", nodeId }, { "removed", subtree.size() } });
    }

    int removeEmptyAutoNode (DawdContext& ctx)
    {
        if (! ctx.tree)
            return 0;

        auto* n = ctx.tree->find (ctx.tree->current);

        if (n == nullptr || ! n->autoCreated || n->isActed() || n->favorite)
            return 0;

        for (auto& other : ctx.tree->nodes)
            if (other.parent == n->id)
                return 0;

        auto removed = n->id;
        auto del = new juce::DynamicObject();
        del->setProperty ("node", removed);

        if (! (bool) opTreeDelete (ctx, juce::var (del)).getProperty ("ok", false))
            return 0;

        forgetNode (ctx, removed);
        return removed;
    }

    juce::var opTreeTerminateFavorite (DawdContext& ctx, const juce::var& cmd)
    {
        auto& t = *ctx.tree;
        auto op = cmd.getProperty ("op", {}).toString();
        auto nodeId = (int) (double) cmd.getProperty ("node", t.current);
        auto node = t.find (nodeId);

        if (node == nullptr)
            return noSuchNode (ctx, nodeId);

        auto on = cmd.getProperty ("on", {});

        if (op == "treeTerminate")
        {
            auto terminating = on.isVoid() ? node->status != "terminated" : (bool) on;

            if (terminating)
            {
                if (node->favorite)
                    return resultObj (false, { { "error", "node is on the path to a favorite" } });

                for (auto& n : t.nodes)
                    if (n.favorite && isAncestorOf (t, nodeId, n.id))
                        return resultObj (false, { { "error", "node is on the path to a favorite" } });

                node->status = "terminated";
                node->favorite = false;

                for (auto& n : t.nodes)
                    if (isAncestorOf (t, nodeId, n.id))
                    {
                        n.status = "terminated";
                        n.favorite = false;
                    }
            }
            else
            {
                node->status = "active";

                for (auto& n : t.nodes)
                    if (isAncestorOf (t, nodeId, n.id))
                        n.status = "active";
            }
        }
        else
        {
            if (node->status == "terminated")
                return resultObj (false, { { "error", "node is terminated" } });

            auto favoriting = on.isVoid() ? ! node->favorite : (bool) on;

            if (favoriting)
            {
                for (auto cur = t.find (nodeId); cur != nullptr; cur = t.find (cur->parent))
                {
                    if (cur->status == "terminated")
                        return resultObj (false, { { "error", "ancestor is terminated" } });

                    cur->favorite = true;
                }
            }
            else
            {
                for (auto& n : t.nodes)
                    if (n.favorite && isAncestorOf (t, nodeId, n.id))
                        return resultObj (false, { { "error", "node is not the end of a favorite path" } });

                node->favorite = false;
            }
        }

        if (! t.save())
            return resultObj (false, { { "error", "cannot write tree.json" } });

        return resultObj (true, { { "node", nodeId },
                                  { op == "treeTerminate" ? "status" : "favorite",
                                    op == "treeTerminate" ? juce::var (node->status) : juce::var (node->favorite) } });
    }

    juce::var opTreeLabel (DawdContext& ctx, const juce::var& cmd)
    {
        auto& t = *ctx.tree;
        auto nodeId = (int) (double) cmd.getProperty ("node", t.current);
        auto node = t.find (nodeId);
        auto label = cmd.getProperty ("label", {}).toString();

        if (node == nullptr)
            return noSuchNode (ctx, nodeId);

        if (label.isEmpty())
            return resultObj (false, { { "error", "no label" } });

        node->label = label;

        if (! t.save())
            return resultObj (false, { { "error", "cannot write tree.json" } });

        return resultObj (true, { { "node", nodeId }, { "label", label } });
    }

    // Note on the node: what was done there and why, for humans who
    // read the tree later (agents fill it during the run). text sets
    // the note ("" deletes), append adds a line. Tree data like
    // the label: no undo, no node action.
    juce::var opTreeNote (DawdContext& ctx, const juce::var& cmd)
    {
        auto& t = *ctx.tree;
        auto nodeId = (int) (double) cmd.getProperty ("node", t.current);
        auto* node = t.find (nodeId);

        if (node == nullptr)
            return noSuchNode (ctx, nodeId);

        // note as an alias for text (field test remix-1: treeNote {note} -> "no text")
        const auto key = cmd.hasProperty ("text") ? "text" : "note";

        if (! cmd.hasProperty (key))
            return resultObj (false, { { "error", "no text: treeNote {text, node?, append?}" } });

        auto text = cmd.getProperty (key, {}).toString().trim();
        const bool append = (bool) cmd.getProperty ("append", false);

        if (append && text.isEmpty())
            return resultObj (false, { { "error", "nothing to append" } });

        auto note = append && node->note.isNotEmpty() ? node->note + "\n" + text : text;

        // Say when another note is overwritten (field test 3: a trackMix
        // landed in the node before, the new note replaced its note)
        const bool replaced = ! append && node->note.isNotEmpty() && node->note != text && text.isNotEmpty();
        const auto previous = node->note;

        // 4000 was just not enough for a final report (field test 1c)
        if (note.length() > 16000)
            return resultObj (false, { { "error", "note too long (max 16000 characters)" } });

        node->note = note;
        node->noteUpdated = note.isEmpty() ? juce::String() : juce::Time::getCurrentTime().toISO8601 (true);

        if (! t.save())
            return resultObj (false, { { "error", "cannot write tree.json" } });

        auto r = resultObj (true, { { "node", nodeId }, { "note", note } });

        if (replaced)
        {
            r.getDynamicObject()->setProperty ("replaced", previous);
            r.getDynamicObject()->setProperty ("hint", "replaced the earlier note of node " + juce::String (nodeId) + " '" + node->label
                                                          + "' (shown in 'replaced') - append: true adds to a note instead");
        }

        return r;
    }
}

