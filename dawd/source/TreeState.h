#pragma once

#include <tracktion_engine/tracktion_engine.h>

// Song tree for dawd: root = seed (song idea), every node is a state of the
// piece (own .tracktionedit file in the project folder), edges = variants.
// State lives in <project folder>/tree.json (schema v3).
//
// Actions at the node are records: kind (collect | select | process),
// op, params, file, created. acted and the take data (type, section, track
// for the + button) are derived from them — no longer stored as loose
// single fields. The loader migrates v1 and v2 files once.
struct NodeAction
{
    int id = 0;
    juce::String kind;      // collect | select | process
    juce::String op;        // addSection | record | addClip | favoriteClip | deleteClip | addPlugin | ...
    juce::var params;       // Action parameters (section, track, ...)
    juce::String file;      // created/used medium for listening
    juce::String created;   // ISO8601

    juce::var toVar() const
    {
        auto o = new juce::DynamicObject();
        o->setProperty ("id", id);
        o->setProperty ("kind", kind);
        o->setProperty ("op", op);
        o->setProperty ("params", params);
        o->setProperty ("file", file);
        o->setProperty ("created", created);
        return juce::var (o);
    }

    static NodeAction fromVar (const juce::var& v)
    {
        NodeAction a;
        a.id = (int) (double) v.getProperty ("id", 0.0);
        a.kind = v.getProperty ("kind", {}).toString();
        a.op = v.getProperty ("op", {}).toString();
        a.params = v.getProperty ("params", {});
        a.file = v.getProperty ("file", {}).toString();
        a.created = v.getProperty ("created", {}).toString();
        return a;
    }
};

struct TreeNode
{
    int id = 0;
    int parent = 0;                 // 0 = root
    juce::String label;
    juce::String note;              // Note: what was done at the node and why (treeNote)
    juce::String noteUpdated;       // ISO8601 of the last change
    juce::String status = "active"; // active | terminated
    bool favorite = false;
    juce::Array<NodeAction> actions;
    juce::String file;              // File name relative to the project folder
    juce::String created;           // ISO8601
    bool autoCreated = false;       // created by auto-branch (undoDelete removes it when it becomes empty)
    juce::String focus;             // what the node works on: "t<i>" track, "song", "" open

    bool isActed() const { return ! actions.isEmpty(); }

    // Take data for the + button come from the last collect action;
    // the take type (audio/midi) is in its params. An auto section
    // (addSection {auto: true}) is a consequence of the take, not its own
    const NodeAction* lastCollectAction() const
    {
        for (int i = actions.size(); --i >= 0;)
            if (actions.getReference (i).kind == "collect" && ! (bool) actions.getReference (i).params.getProperty ("auto", false))
                return &actions.getReference (i);

        return nullptr;
    }

    // Last select action for a target (clip: op + track + name, section:
    // op + name) — the favorite state, false if never marked.
    static bool lastSelectOn (const juce::Array<NodeAction>& actions, const juce::String& op,
                              const juce::String& name, int track)
    {
        for (int i = actions.size(); --i >= 0;)
        {
            auto& a = actions.getReference (i);

            if (a.kind != "select" || a.op != op
                || a.params.getProperty ("name", {}).toString() != name)
                continue;

            if (track >= 0 && (int) (double) a.params.getProperty ("track", -1.0) != track)
                continue;

            return (bool) a.params.getProperty ("on", true);
        }

        return false;
    }

    // Favorite material at the node — per target the last select action
    // decides; the tree filter "nur Favoriten" (favorites only) also shows these nodes.
    bool hasFavorites() const
    {
        for (auto& a : actions)
            if (a.kind == "select" && (a.op == "favoriteClip" || a.op == "favoriteSection")
                && lastSelectOn (actions, a.op, a.params.getProperty ("name", {}).toString(),
                                 (int) (double) a.params.getProperty ("track", -1.0)))
                return true;

        return false;
    }
};

struct TreeState
{
    int version = 3;
    int root = 0;
    int current = 0;
    int nextId = 1;
    int nextActionId = 1;
    // The tree builds itself from the actions: an action of a different kind
    // than that of the current (acted) node first creates a child node
    // (OpRegistry.cpp, executeOp). Can be turned off per project (treeSettings).
    bool autoBranch = true;
    // Audio of the song (audioSettings): rate that dawd sets the device to on
    // opening (0 = what the device has), bit depth of new recordings
    int sampleRate = 0;
    int recordBitDepth = 24;
    juce::Array<TreeNode> nodes;
    juce::File projectDir;

    // Not in the file: what is not on disk yet (saveCurrentEdit, notSaved)
    bool unsaved = false;               // the song changed since its last save
    bool editFailed = false;            // the last save of the node file failed
    mutable bool treeFailed = false;    // the last save of tree.json failed

    TreeNode* find (int id)
    {
        for (auto& n : nodes)
            if (n.id == id)
                return &n;

        return nullptr;
    }

    const TreeNode* find (int id) const
    {
        for (auto& n : nodes)
            if (n.id == id)
                return &n;

        return nullptr;
    }

    // Attach a new action to a node — the only write path for
    // actions. Saving is done by the caller (or recordNodeAction in Dawd).
    NodeAction appendAction (int nodeId, const juce::String& kind, const juce::String& op,
                             const juce::var& params, const juce::String& file)
    {
        NodeAction a;
        a.id = nextActionId++;
        a.kind = kind;
        a.op = op;
        a.params = params;
        a.file = file;
        a.created = juce::Time::getCurrentTime().toISO8601 (true);

        if (auto* n = find (nodeId))
            n->actions.add (a);

        return a;
    }

    juce::var toVar() const
    {
        auto o = new juce::DynamicObject();
        o->setProperty ("version", version);
        o->setProperty ("root", root);
        o->setProperty ("current", current);
        o->setProperty ("nextId", nextId);
        o->setProperty ("nextActionId", nextActionId);
        o->setProperty ("autoBranch", autoBranch);
        o->setProperty ("sampleRate", sampleRate);
        o->setProperty ("recordBitDepth", recordBitDepth);

        juce::Array<juce::var> list;

        for (auto& n : nodes)
        {
            auto no = new juce::DynamicObject();
            no->setProperty ("id", n.id);
            no->setProperty ("parent", n.parent);
            no->setProperty ("label", n.label);
            no->setProperty ("note", n.note);
            no->setProperty ("noteUpdated", n.noteUpdated);
            no->setProperty ("status", n.status);
            no->setProperty ("favorite", n.favorite);
            no->setProperty ("file", n.file);
            no->setProperty ("created", n.created);
            no->setProperty ("auto", n.autoCreated);
            no->setProperty ("focus", n.focus);

            juce::Array<juce::var> actions;

            for (auto& a : n.actions)
                actions.add (a.toVar());

            no->setProperty ("actions", actions);

            // Derived fields — the UI and existing clients keep reading
            // them: acted + origin from the first action, take data from
            // the last collect action, favorite material (select).
            auto acted = n.isActed();
            auto* first = acted ? &n.actions.getReference (0) : nullptr;
            auto* media = n.lastCollectAction();

            no->setProperty ("acted", acted);
            no->setProperty ("actedBy", first != nullptr ? first->op : juce::String());
            no->setProperty ("actionFile", first != nullptr ? first->file : juce::String());
            no->setProperty ("takeType", media != nullptr
                                                ? media->params.getProperty ("type", {}).toString()
                                                : juce::String());
            no->setProperty ("takeSection", media != nullptr
                                                ? media->params.getProperty ("section", {}).toString()
                                                : juce::String());
            no->setProperty ("takeTrack", media != nullptr
                                              ? (int) (double) media->params.getProperty ("track", -1.0)
                                              : -1);
            no->setProperty ("hasFavorites", n.hasFavorites());
            list.add (juce::var (no));
        }

        o->setProperty ("nodes", list);
        return juce::var (o);
    }

    // Map v2 kinds (section | audio | midi | processing) to the new ones:
    // clip edit and plugins are process, everything else collect. The take type
    // (audio/midi) was in the old kind — it moves into the params, the
    // derivation reads it from there.
    static NodeAction migrateAction (NodeAction a)
    {
        auto oldKind = a.kind;

        if (oldKind != "collect" && oldKind != "select" && oldKind != "process")
        {
            a.kind = (a.op == "deleteClip" || a.op == "trimClip" || a.op == "moveClip"
                      || a.op == "addPlugin") ? "process" : "collect";

            if (auto* po = a.params.getDynamicObject();
                po != nullptr && a.kind == "collect"
                && (a.op == "record" || a.op == "addClip" || a.op == "addMidiClip")
                && po->getProperty ("type").toString().isEmpty()
                && (oldKind == "audio" || oldKind == "midi"))
                po->setProperty ("type", oldKind);
        }

        return a;
    }

    static TreeState fromVar (const juce::var& v, const juce::File& dir)
    {
        TreeState t;
        t.projectDir = dir;
        t.version = (int) (double) v.getProperty ("version", 1.0);
        t.root = (int) (double) v.getProperty ("root", 0.0);
        t.current = (int) (double) v.getProperty ("current", 0.0);
        t.nextId = (int) (double) v.getProperty ("nextId", 1.0);
        t.nextActionId = (int) (double) v.getProperty ("nextActionId", 1.0);
        t.autoBranch = (bool) v.getProperty ("autoBranch", true);
        t.sampleRate = (int) v.getProperty ("sampleRate", 0);
        t.recordBitDepth = (int) v.getProperty ("recordBitDepth", 24);

        for (auto& nv : * v.getProperty ("nodes", {}).getArray())
        {
            TreeNode n;
            n.id = (int) (double) nv.getProperty ("id", 0.0);
            n.parent = (int) (double) nv.getProperty ("parent", 0.0);
            n.label = nv.getProperty ("label", {}).toString();
            n.note = nv.getProperty ("note", {}).toString();
            n.noteUpdated = nv.getProperty ("noteUpdated", {}).toString();
            n.status = nv.getProperty ("status", "active").toString();
            n.favorite = (bool) nv.getProperty ("favorite", false);
            n.file = nv.getProperty ("file", {}).toString();
            n.created = nv.getProperty ("created", {}).toString();
            n.autoCreated = (bool) nv.getProperty ("auto", false);
            n.focus = nv.getProperty ("focus", {}).toString();

            if (auto actionsVar = nv.getProperty ("actions", {}); actionsVar.isArray())
            {
                for (auto& av : *actionsVar.getArray())
                    n.actions.add (migrateAction (NodeAction::fromVar (av)));
            }
            else
            {
                // v1 migration: the old fields become an action.
                // actedBy says what made the node acted; the take data
                // (type, section, track) move into its params.
                auto acted = (bool) nv.getProperty ("acted", false);
                auto actedBy = nv.getProperty ("actedBy", {}).toString();

                if (acted && actedBy.isNotEmpty())
                {
                    NodeAction a;
                    a.id = t.nextActionId++;
                    a.op = actedBy;
                    a.file = nv.getProperty ("actionFile", {}).toString();
                    a.created = n.created;
                    a.kind = "collect";     // v1 only knew structure and media work

                    auto params = new juce::DynamicObject();
                    params->setProperty ("type", nv.getProperty ("takeType", {}).toString());
                    params->setProperty ("section", nv.getProperty ("takeSection", {}).toString());
                    params->setProperty ("track", (int) (double) nv.getProperty ("takeTrack", -1.0));
                    a.params = juce::var (params);

                    n.actions.add (a);
                }
            }

            t.nodes.add (n);
        }

        t.version = 3;
        return t;
    }

    static juce::File treeFile (const juce::File& dir)
    {
        return dir.getChildFile ("tree.json");
    }

    bool save() const
    {
        treeFailed = ! TreeState::treeFile (projectDir).replaceWithText (juce::JSON::toString (toVar()));
        return ! treeFailed;
    }

    static bool load (TreeState& out, const juce::File& dir)
    {
        auto f = treeFile (dir);

        if (! f.existsAsFile())
            return false;

        auto v = juce::JSON::parse (f.loadFileAsString());

        if (! v.isObject())
            return false;

        out = fromVar (v, dir);
        return true;
    }
};
