#pragma once

#include "Dawd.h"

// Undo/redo via snapshots: before and after every undoable
// op (isUndoableOp) executeOp remembers the edit of the node (ValueTree copy,
// after flushState) and its actions. Undo writes back the before state
// and loads it; if the op created a node via auto-branch, it disappears
// with it. Redo restores the after state (including the created node).
// Only the actions of the affected node are rolled back — labels,
// favorites, terminate in the tree stay. The history is per project; ops
// that rebuild the tree (reset, delete, compact, project change) clear it.
namespace dawd
{
    struct UndoSnap
    {
        int node = 0;
        juce::Array<NodeAction> actions;
        juce::ValueTree edit;
    };

    struct UndoStep
    {
        juce::String op;
        UndoSnap before, after;
        TreeNode createdNode;   // id > 0: the op created it (auto-branch, bounceNode)
        juce::ValueTree createdBase;   // Base state of the created node, if not the before state (bounceNode)
        // One gesture = one step: same key as the last step
        // (OSC address of a fader) and less than gestureGapMs after it ->
        // pushUndo only updates its after state. Empty = own step.
        juce::String mergeKey;
        juce::uint32 time = 0;
        int chatTurn = 0;   // > 0: op of the chat agent in this step of the chat (agentUndo)
    };

    constexpr juce::uint32 gestureGapMs = 1000;

    constexpr int maxUndoSteps = 50;

    // Ops that undo covers: all with a node action (except record — the
    // recording ends via the timer) and the fine-tuning of the edit
    bool isUndoableOp (const juce::String& op);

    // Ops after which the history no longer fits
    bool clearsUndo (const juce::String& op);

    // Snapshot possible: tree open, the edit is the node's, no recording
    bool canSnapshot (DawdContext&);
    UndoSnap takeSnapshot (DawdContext&);

    void pushUndo (DawdContext&, UndoStep step);
    void clearUndo (DawdContext&);

    // Discard steps that concern a (meanwhile removed) node
    void forgetNode (DawdContext&, int node);

    // Error text or "", op = the undone / redone op;
    // removed = the auto node that the undo removed (id 0: none)
    juce::String undoLast (DawdContext&, juce::String& op, TreeNode* removed = nullptr);
    juce::String redoLast (DawdContext&, juce::String& op);

    // If an undo removed the node: reason for "no such node", else ""
    juce::String removedByUndo (DawdContext&, int node);

    // Undo steps of a chat step (turn): count in the undo history, whether
    // they lie on top of it (nothing else after the first of them — only then
    // agentUndo can take back exactly these), and how many wait in redo
    struct ChatTurnSteps
    {
        int undo = 0, redo = 0;
        bool onTop = false;
    };

    ChatTurnSteps chatTurnSteps (DawdContext&, int turn);

    // Fuer state: {canUndo, canRedo, undoOp, redoOp}
    juce::var undoInfo (DawdContext&);
}
