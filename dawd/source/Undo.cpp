#include "Undo.h"
#include "EngineHelpers.h"

#include <set>

namespace dawd
{
    struct UndoHistory
    {
        std::vector<UndoStep> undo, redo;
        std::set<int> removed;   // auto nodes removed by undo (for "no such node")
        std::optional<UndoStep> recording;   // started, takes not collected yet (beginRecordUndo)
    };

    namespace
    {
        UndoHistory& history (DawdContext& ctx)
        {
            if (! ctx.undoHistory)
                ctx.undoHistory = std::make_shared<UndoHistory>();

            return *ctx.undoHistory;
        }

        // Deep copy: params are DynamicObjects that could be changed later
        juce::Array<NodeAction> copyActions (const juce::Array<NodeAction>& actions)
        {
            juce::Array<NodeAction> out;

            for (auto a : actions)
            {
                a.params = juce::JSON::parse (juce::JSON::toString (a.params));
                out.add (a);
            }

            return out;
        }

        // Recording ended by itself (disk full, playback stopped), takes not
        // collected: loading another state now would lose them
        const char* const recordingWaits = "the recording is not finished: record {on: false} first";

        juce::File editFileOf (TreeState& t, const TreeNode& n)
        {
            return t.projectDir.getChildFile (n.file);
        }

        bool writeEdit (const juce::ValueTree& state, const juce::File& f)
        {
            auto xml = state.createXml();
            return xml != nullptr && xml->writeTo (f);
        }

        // Which input feeds which track (armTrack, assignInput) is no undo step,
        // but it is part of the edit: a snapshot would arm tracks again that were
        // disarmed since, and the next recording would take them too. So the state
        // to load gets the assignments of now; a track that only comes back with
        // it keeps the ones it had.
        juce::ValueTree withCurrentInputs (DawdContext& ctx, const juce::ValueTree& snapshot)
        {
            auto out = snapshot.createCopy();

            if (ctx.edit == nullptr)
                return out;

            auto inputs = ctx.edit->state.getChildWithName (te::IDs::INPUTDEVICES).createCopy();

            if (! inputs.isValid())
                inputs = juce::ValueTree (te::IDs::INPUTDEVICES);

            auto old = out.getChildWithName (te::IDs::INPUTDEVICES);

            for (const auto& device : old)
                for (const auto& dest : device)
                {
                    if (! dest.hasType (te::IDs::INPUTDEVICEDESTINATION)
                        || te::findTrackForID (*ctx.edit, te::EditItemID::fromProperty (dest, te::IDs::targetID)) != nullptr)
                        continue;

                    juce::ValueTree to;

                    for (const auto& d : inputs)
                        if (d[te::IDs::deviceID] == device[te::IDs::deviceID] && d[te::IDs::name] == device[te::IDs::name])
                            to = d;

                    if (! to.isValid())
                    {
                        to = device.createCopy();
                        to.removeAllChildren (nullptr);
                        inputs.appendChild (to, nullptr);
                    }

                    to.appendChild (dest.createCopy(), nullptr);
                }

            // Targets that do not exist in this state go when the engine loads it
            if (old.isValid())
                out.removeChild (old, nullptr);

            out.appendChild (inputs, nullptr);
            return out;
        }

        // Write back the state of a node, make the node current, load the edit
        juce::String applySnapshot (DawdContext& ctx, const UndoSnap& s)
        {
            auto& t = *ctx.tree;
            auto* n = t.find (s.node);

            if (n == nullptr)
                return "node " + juce::String (s.node) + " no longer exists";

            auto file = editFileOf (t, *n);

            if (! writeEdit (withCurrentInputs (ctx, s.edit), file))
                return "cannot write " + file.getFileName();

            n->actions = copyActions (s.actions);
            t.current = s.node;

            if (! t.save())
                return "cannot write tree.json";

            loadNodeEdit (ctx, file);
            return {};
        }
    }

    bool isUndoableOp (const juce::String& op)
    {
        static const std::set<juce::String> ops = {
            "addSection", "updateSection", "moveSection", "addClip", "addMidiClip", "createTrack", "deleteTrack",
            "pickInstrument", "favoriteClip", "favoriteSection", "deleteClip", "undoDelete", "trimClip",
            "moveClip", "setMidiNotes", "editNotes", "setControllers", "quantizeClip", "addPlugin", "removePlugin", "addLayer", "setLayer", "removeLayer", "renamePlugin", "renameTrack", "linkPlugin", "setChain", "connect",
            "disconnect", "setAutomation", "clearAutomation", "captureAutomation", "setModifier", "clearModifier", "setParameter", "setModulation", "setCable", "loadPreset", "setPluginFile", "setControllerNames", "setEdge", "setWet",
            "trackMix", "laneActive", "setSamples", "sliceSample", "splitClip", "duplicateClip", "duplicateSection", "setClip", "deleteSection", "addMidiFromAudio", "stretchClip", "warpClip", "loopClip", "processClip", "addClipPlugin", "removeClipPlugin", "correctPitch", "repairClip", "setClipAra",
            "freezeTrack", "flattenTrack", "compLane", "createGroup", "setGroup", "removeGroup", "groupMix", "mainMix", "recallMixSnapshot", "loadTrackPreset", "applyRecipe",
            "addMarker", "updateMarker", "deleteMarker", "setVideo", "addVideoAudio",
            "addSubsection", "updateSubsection", "deleteSubsection",
            "addSongMark", "updateSongMark", "deleteSongMark",   // no node action, but undo
            "pluginWindow",   // only closing after a change in the editor (executeOp)
            "bounceNode",     // creates a node: undo removes it like an auto node
        };

        return ops.count (op) > 0;
    }

    bool clearsUndo (const juce::String& op)
    {
        // treeClose clears itself (opTreeClose): a parked project that
        // becomes active again keeps its history
        return op == "treeOpen" || op == "treeSeed" || op == "treeReset"
            || op == "treeDelete" || op == "treeCompact" || op == "newEdit"
            || op == "openTestProject";
    }

    bool canSnapshot (DawdContext& ctx)
    {
        if (! ctx.tree || ctx.edit == nullptr || isRecording (ctx) || history (ctx).recording)
            return false;

        auto* cur = ctx.tree->find (ctx.tree->current);
        return cur != nullptr && editFilePath (*ctx.edit) == editFileOf (*ctx.tree, *cur);
    }

    UndoSnap takeSnapshot (DawdContext& ctx)
    {
        UndoSnap s;
        s.node = ctx.tree->current;
        s.actions = copyActions (ctx.tree->find (s.node)->actions);
        ctx.edit->flushState();
        s.edit = ctx.edit->state.createCopy();
        applySavedListening (s.edit, listeningMutes (ctx, *ctx.edit));   // Listening aids are not part of the state
        return s;
    }

    void pushUndo (DawdContext& ctx, UndoStep step)
    {
        auto& h = history (ctx);
        step.time = juce::Time::getMillisecondCounter();

        // Fader gesture via OSC: values every 60 ms, but one step. A drag in the
        // Flow UI has a key of its own ("ui:<n>"), so a pause in it does not split it
        if (step.mergeKey.isNotEmpty() && ! h.undo.empty())
            if (auto& prev = h.undo.back(); prev.mergeKey == step.mergeKey && prev.after.node == step.before.node
                                            && (step.mergeKey.startsWith ("gesture:ui:") || step.time - prev.time < gestureGapMs))
            {
                prev.after = std::move (step.after);
                prev.time = step.time;
                h.redo.clear();
                return;
            }

        h.undo.push_back (std::move (step));

        if ((int) h.undo.size() > maxUndoSteps)
            h.undo.erase (h.undo.begin());

        h.redo.clear();
    }

    void beginRecordUndo (DawdContext& ctx, UndoSnap before, int createdNode)
    {
        UndoStep step;
        step.op = "record";
        step.before = std::move (before);
        step.createdNode.id = createdNode;
        history (ctx).recording = std::move (step);
    }

    std::optional<UndoStep> takeRecordUndo (DawdContext& ctx)
    {
        auto& h = history (ctx);

        if (! h.recording || isRecording (ctx) || ! ctx.armedTakes.empty())
            return {};

        auto step = std::move (*h.recording);
        h.recording.reset();

        if (! ctx.tree)
            return {};

        const int created = step.createdNode.id;

        // Nothing came in: the node of the start went away with its empty lane
        if (created > 0 && ctx.tree->find (created) == nullptr)
            return {};

        // Another node was loaded before the stop: no step fits, and the older
        // ones of this node would take the takes with them
        if (ctx.tree->current != (created > 0 ? created : step.before.node) || ! canSnapshot (ctx))
        {
            forgetNode (ctx, step.before.node);
            return {};
        }

        step.after = takeSnapshot (ctx);

        if (created > 0)
            step.createdNode = *ctx.tree->find (created);

        return step;
    }

    void clearUndo (DawdContext& ctx)
    {
        auto& h = history (ctx);
        h.undo.clear();
        h.redo.clear();
        h.removed.clear();
        h.recording.reset();
    }

    void forgetNode (DawdContext& ctx, int node)
    {
        auto& h = history (ctx);

        for (auto* list : { &h.undo, &h.redo })
            list->erase (std::remove_if (list->begin(), list->end(), [node] (const UndoStep& st)
                         { return st.before.node == node || st.after.node == node || st.createdNode.id == node; }),
                         list->end());
    }

    juce::String restoreSnapshot (DawdContext& ctx, const UndoSnap& s)
    {
        return applySnapshot (ctx, s);
    }

    juce::String undoLast (DawdContext& ctx, juce::String& op, TreeNode* removed)
    {
        auto& h = history (ctx);

        if (h.recording)
            return recordingWaits;

        if (h.undo.empty())
            return "nothing to undo";

        auto step = h.undo.back();
        auto& t = *ctx.tree;
        op = step.op;

        // Node created by auto-branch: disappears — but not if it was
        // branched further by hand in the meantime
        if (step.createdNode.id > 0)
            for (auto& n : t.nodes)
                if (n.parent == step.createdNode.id)
                    return "node " + juce::String (step.createdNode.id) + juce::String::fromUTF8 (" has branches now — undo stops here");

        flushAutosave (ctx);

        if (auto err = applySnapshot (ctx, step.before); err.isNotEmpty())
        {
            h.undo.pop_back();   // no longer applicable — discard
            return err;
        }

        if (step.createdNode.id > 0)
        {
            // Redo brings the node back as it is now — with the note
            // and label that were added after the op
            if (auto* n = t.find (step.createdNode.id))
                step.createdNode = *n;

            if (removed != nullptr)
                *removed = step.createdNode;

            h.removed.insert (step.createdNode.id);

            for (int i = t.nodes.size(); --i >= 0;)
                if (t.nodes.getReference (i).id == step.createdNode.id)
                    t.nodes.remove (i);

            t.projectDir.getChildFile (step.createdNode.file).deleteFile();
            t.projectDir.getChildFile ("node-" + juce::String (step.createdNode.id) + ".base.tracktionedit").deleteFile();
            t.save();
        }

        h.undo.pop_back();
        h.redo.push_back (step);
        return {};
    }

    juce::String redoLast (DawdContext& ctx, juce::String& op)
    {
        auto& h = history (ctx);

        if (h.recording)
            return recordingWaits;

        if (h.redo.empty())
            return "nothing to redo";

        auto step = h.redo.back();
        auto& t = *ctx.tree;
        op = step.op;
        flushAutosave (ctx);

        // Restore a created node: record, base = state of the parent node
        if (step.createdNode.id > 0 && t.find (step.createdNode.id) == nullptr)
        {
            if (t.find (step.createdNode.parent) == nullptr)
            {
                h.redo.pop_back();
                return "node " + juce::String (step.createdNode.parent) + " no longer exists";
            }

            writeEdit (step.createdBase.isValid() ? step.createdBase : step.before.edit, t.projectDir.getChildFile (
                "node-" + juce::String (step.createdNode.id) + ".base.tracktionedit"));
            t.nodes.add (step.createdNode);
            t.nextId = juce::jmax (t.nextId, step.createdNode.id + 1);
            h.removed.erase (step.createdNode.id);
        }

        if (auto err = applySnapshot (ctx, step.after); err.isNotEmpty())
        {
            h.redo.pop_back();
            return err;
        }

        h.redo.pop_back();
        h.undo.push_back (step);
        return {};
    }

    juce::String removedByUndo (DawdContext& ctx, int node)
    {
        auto& h = history (ctx);

        if (h.removed.count (node) == 0)
            return {};

        for (auto& st : h.redo)
            if (st.createdNode.id == node)
                return "node " + juce::String (node) + " was removed by undo; redo brings it back"
                     + (st.createdNode.note.isNotEmpty() ? " with its note" : "");

        return "node " + juce::String (node) + " was removed by undo; redo is no longer possible (a newer op dropped it)";
    }

    ChatTurnSteps chatTurnSteps (DawdContext& ctx, int turn)
    {
        auto& h = history (ctx);
        ChatTurnSteps r;
        bool other = false;   // a step of something else after the first one of the turn

        for (auto& st : h.undo)
            if (st.chatTurn == turn)
                ++r.undo;
            else if (r.undo > 0)
                other = true;

        for (auto& st : h.redo)
            if (st.chatTurn == turn)
                ++r.redo;

        r.onTop = r.undo > 0 && ! other;
        return r;
    }

    juce::var undoInfo (DawdContext& ctx)
    {
        auto& h = history (ctx);
        return resultObj (true, { { "canUndo", ! h.undo.empty() },
                                  { "canRedo", ! h.redo.empty() },
                                  { "undoOp", h.undo.empty() ? juce::String() : h.undo.back().op },
                                  { "redoOp", h.redo.empty() ? juce::String() : h.redo.back().op } });
    }
}
