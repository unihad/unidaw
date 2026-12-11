#include "Ops.h"
#include "../OpRegistry.h"
#include "../PluginWindows.h"

// Several projects open at once: one active project owns transport and
// devices, the others are parked in ctx.parked with edit, song tree, undo
// history and listening state (ARCHITECTURE.md, several open projects).
namespace dawd
{
    namespace
    {
        // Ops that need transport, devices, plugin windows or run on after
        // the command (jobs in steps on the message thread): only in the
        // active project. Opening and switching only from the active one.
        const juce::StringArray& activeOnlyOps()
        {
            static const juce::StringArray ops { "play", "loop", "position", "levels", "liveAnalyzer", "record", "monitor",
                                                 "armTrack", "pluginWindow", "pluginWindowSim",
                                                 "automationRecord", "matchSound", "tuneSound",
                                                 "treeOpen", "treeSeed", "openTestProject",
                                                 "newEdit", "switchProject", "quit" };
            return ops;
        }

        juce::File dirOf (const std::optional<TreeState>& t)
        {
            return t ? t->projectDir : juce::File();
        }

        void swapWith (DawdContext& ctx, ProjectSlot& s)
        {
            std::swap (ctx.edit, s.edit);
            std::swap (ctx.tree, s.tree);
            std::swap (ctx.undoHistory, s.undoHistory);
            std::swap (ctx.deletedClips, s.deletedClips);
            std::swap (ctx.recordedTakes, s.recordedTakes);
            std::swap (ctx.listenState, s.listenState);
            std::swap (ctx.savedMute, s.savedMute);
        }

        // -1 = the active project, >= 0 = index in ctx.parked,
        // -2 = not open (error set)
        int findProject (DawdContext& ctx, const juce::String& name, juce::String& error)
        {
            auto matches = [&name] (const juce::File& dir)
            {
                return (juce::File::isAbsolutePath (name) && juce::File (name) == dir) || dir.getFileName() == name;
            };

            juce::Array<int> found;

            if (ctx.tree && matches (ctx.tree->projectDir))
                found.add (-1);

            for (int i = 0; i < (int) ctx.parked.size(); ++i)
                if (matches (dirOf (ctx.parked[(size_t) i].tree)))
                    found.add (i);

            if (found.size() == 1)
                return found[0];

            error = found.isEmpty() ? "project not open: " + name
                                    : "project name is ambiguous: " + name + " (use the full path)";
            return -2;
        }

        juce::var projectInfo (const TreeState& t, bool active)
        {
            return resultObj (true, { { "dir", t.projectDir.getFullPathName() },
                                      { "name", t.projectDir.getFileName() },
                                      { "active", active },
                                      { "node", t.current } });
        }
    }

    void callWhenSwappedBack (DawdContext& ctx, std::function<void()> fn)
    {
        juce::MessageManager::callAsync ([&ctx, fn]
        {
            if (ctx.addressDepth > 0)
                juce::Timer::callAfterDelay (5, [&ctx, fn] { callWhenSwappedBack (ctx, fn); });
            else
                fn();
        });
    }

    void parkActiveProject (DawdContext& ctx)
    {
        if (! ctx.tree)
            return;   // a bare edit without a song tree is replaced as before

        // Windows close with a note of a change in the editor (action, undo)
        for (auto& id : openPluginWindowIds (ctx))
        {
            auto close = new juce::DynamicObject();
            close->setProperty ("plugin", id);
            close->setProperty ("open", false);
            executeOp (ctx, "pluginWindow", juce::var (close));
        }

        flushAutosave (ctx);
        clearMeters (ctx);

        if (ctx.edit != nullptr)
        {
            if (ctx.monitorOn)
            {
                auto off = new juce::DynamicObject();
                off->setProperty ("on", false);
                opMonitor (ctx, juce::var (off));
            }

            auto& tc = ctx.edit->getTransport();
            tc.stop (false, true);
            finishAutomationPass (ctx);   // a running pass books its curves here
            ctx.playEnd = -1;
            ctx.playStop->stopTimer();
            disarmRecording (ctx);
            saveCurrentEdit (ctx);
            tc.freePlaybackContext();   // a parked project computes nothing
        }

        ctx.armedTakes.clear();
        ctx.pendingTakeSection = {};
        ctx.monitorOn = false;

        ProjectSlot slot;
        swapWith (ctx, slot);   // ctx is empty now
        ctx.parked.push_back (std::move (slot));
    }

    void activateParked (DawdContext& ctx, int index)
    {
        jassert (! ctx.tree && ctx.edit == nullptr);
        swapWith (ctx, ctx.parked[(size_t) index]);
        ctx.parked.erase (ctx.parked.begin() + index);
        interfaceProjectChanged (ctx);   // interface mix of the project onto the device
        audioProjectChanged (ctx);       // rate and bit depth of the song
    }

    juce::var runInProject (DawdContext& ctx, const juce::String& op, const juce::var& cmd, bool& handled)
    {
        handled = false;

        auto notActive = [&op] (const juce::String& dir)
        {
            return resultObj (false, { { "error", "project not active: " + dir + " (" + op
                                                  + " runs only in the active project, switchProject first)" } });
        };

        // Inside a command for a parked project (batch): same limits
        if (ctx.addressDepth > 0 && activeOnlyOps().contains (op))
        {
            handled = true;
            return notActive (dirOf (ctx.tree).getFullPathName());
        }

        if (! cmd.isObject() || ! cmd.hasProperty ("project") || op == "listProjects" || op == "switchProject")
            return {};

        juce::String error;
        const auto name = cmd.getProperty ("project", {}).toString();
        const int index = findProject (ctx, name, error);

        if (index == -1)
            return {};   // the active project: runs normally

        handled = true;

        if (index == -2)
            return resultObj (false, { { "error", error } });

        const auto dir = dirOf (ctx.parked[(size_t) index].tree).getFullPathName();

        // Closing a parked project: save, drop the slot; the active one stays
        if (op == "treeClose")
        {
            if (auto& slot = ctx.parked[(size_t) index]; slot.edit != nullptr)
            {
                swapWith (ctx, slot);
                saveCurrentEdit (ctx);
                swapWith (ctx, slot);
            }

            ctx.parked.erase (ctx.parked.begin() + index);
            return resultObj (true, { { "closed", true }, { "project", dir },
                                      { "active", ctx.tree ? ctx.tree->projectDir.getFullPathName() : juce::String() } });
        }

        if (activeOnlyOps().contains (op))
            return notActive (dir);

        // Pending autosave and meters belong to the active project
        flushAutosave (ctx);
        clearMeters (ctx);

        // The slot may move while the command runs (nested commands
        // close or open nothing: treeOpen/treeSeed/switchProject are refused) —
        // address it by index, which stays valid
        swapWith (ctx, ctx.parked[(size_t) index]);
        ++ctx.addressDepth;
        auto result = executeOp (ctx, op, cmd);
        --ctx.addressDepth;

        // A parked project has no autosave timer: save at once
        if (auto* def = findOp (op); def != nullptr && def->mutating && ctx.edit != nullptr && ctx.tree
                                     && (bool) result.getProperty ("ok", false))
            saveCurrentEdit (ctx);

        clearMeters (ctx);
        swapWith (ctx, ctx.parked[(size_t) index]);

        // treeClose inside a batch for this project emptied the slot
        if (auto& slot = ctx.parked[(size_t) index]; ! slot.tree && slot.edit == nullptr)
            ctx.parked.erase (ctx.parked.begin() + index);

        if (auto* o = result.getDynamicObject())
            o->setProperty ("project", dir);

        return result;
    }

    juce::var opListProjects (DawdContext& ctx, const juce::var&)
    {
        juce::Array<juce::var> list;

        if (ctx.tree)
            list.add (projectInfo (*ctx.tree, true));

        for (auto& s : ctx.parked)
            if (s.tree)
                list.add (projectInfo (*s.tree, false));

        for (auto& v : list)
            v.getDynamicObject()->removeProperty ("ok");

        return resultObj (true, { { "projects", list },
                                  { "active", ctx.tree ? ctx.tree->projectDir.getFullPathName() : juce::String() } });
    }

    juce::var opSwitchProject (DawdContext& ctx, const juce::var& cmd)
    {
        const auto name = cmd.getProperty ("project", {}).toString();

        if (name.isEmpty())
            return resultObj (false, { { "error", "no project (dir or folder name of an open project)" } });

        juce::String error;
        const int index = findProject (ctx, name, error);

        if (index == -2)
            return resultObj (false, { { "error", error } });

        if (index >= 0)
        {
            const auto target = dirOf (ctx.parked[(size_t) index].tree);
            parkActiveProject (ctx);

            // Parking appended the old project: find the target again
            for (int i = 0; i < (int) ctx.parked.size(); ++i)
                if (dirOf (ctx.parked[(size_t) i].tree) == target)
                {
                    activateParked (ctx, i);
                    break;
                }
        }

        return resultObj (true, { { "active", ctx.tree->projectDir.getFullPathName() },
                                  { "node", ctx.tree->current },
                                  { "open", (int) ctx.parked.size() + 1 } });
    }
}
