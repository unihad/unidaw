#include "Ops.h"
#include "../OpRegistry.h"
#include "../PluginWindows.h"
#include "../Undo.h"

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <thread>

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
            static const juce::StringArray ops { "play", "playCursor", "loop", "position", "levels", "liveAnalyzer", "record", "monitor",
                                                 "armTrack", "pluginWindow", "pluginWindowSim",
                                                 "automationRecord", "captureAutomation", "matchSound", "tuneSound",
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
            std::swap (ctx.playCursor, s.playCursor);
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

        // Project folders on this computer (findProjects, global search): a
        // folder with a song tree (tree.json) anywhere under the home
        // folder, hidden folders left out, directory links not followed.
        // The walk runs on a thread of its own and is kept; a query older
        // than rescanAfter starts the next walk and answers from the last
        // one meanwhile. The thread holds the state by shared_ptr and
        // touches nothing of JUCE — the daemon may end while it walks.
        struct ProjectScan
        {
            std::mutex lock;
            std::condition_variable done;
            std::string root;                  // home folder of the last walk
            std::vector<std::string> dirs;     // project folders found
            bool scanned = false, running = false;
            std::chrono::steady_clock::time_point finished;
        };

        constexpr auto rescanAfter = std::chrono::seconds (30);

        std::shared_ptr<ProjectScan> projectScan()
        {
            static auto scan = std::make_shared<ProjectScan>();
            return scan;
        }

        void walkForProjects (std::shared_ptr<ProjectScan> scan, std::string root)
        {
            namespace fs = std::filesystem;
            std::vector<std::string> found;
            std::error_code ec;

            for (fs::recursive_directory_iterator it (root, fs::directory_options::skip_permission_denied, ec), end;
                 ! ec && it != end; it.increment (ec))
            {
                std::error_code fec;

                if (! it->is_directory (fec) || it->is_symlink (fec))
                    continue;

                if (it->path().filename().string().rfind (".", 0) == 0)
                {
                    it.disable_recursion_pending();
                    continue;
                }

                if (fs::is_regular_file (it->path() / "tree.json", fec))
                    found.push_back (it->path().string());
            }

            const std::lock_guard<std::mutex> sl (scan->lock);
            scan->dirs = std::move (found);
            scan->root = root;
            scan->scanned = true;
            scan->running = false;
            scan->finished = std::chrono::steady_clock::now();
            scan->done.notify_all();
        }

        // The project folders of the last walk; starts a walk if there was
        // none, the home folder changed or the last one is old. The very
        // first query waits up to a second for it. indexing: a walk runs
        // and the list may be incomplete.
        std::vector<std::string> knownProjectDirs (bool& indexing)
        {
            auto scan = projectScan();
            const auto root = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName().toStdString();
            std::unique_lock<std::mutex> sl (scan->lock);
            const bool fresh = scan->scanned && scan->root == root;

            if (! scan->running && (! fresh || std::chrono::steady_clock::now() - scan->finished > rescanAfter))
            {
                scan->running = true;
                std::thread (walkForProjects, scan, root).detach();
            }

            if (! fresh)
                scan->done.wait_for (sl, std::chrono::seconds (1), [&] { return ! scan->running; });

            indexing = scan->running && ! (scan->scanned && scan->root == root);
            return scan->root == root ? scan->dirs : std::vector<std::string>();
        }

        // Last change of a project: its song tree or a file saved into its
        // folder (node files are replaced by rename, that touches the folder)
        juce::Time lastChangeOf (const juce::File& dir)
        {
            return juce::jmax (dir.getChildFile ("tree.json").getLastModificationTime(), dir.getLastModificationTime());
        }
    }

    // findProjects {query?, limit? (default 20, at most 200)}: unidaw projects
    // on this computer (folders with a song tree under the home folder, plus
    // the open ones) — name (folder name), dir, modified, open, active; every
    // word of the query in the name, the name starting with it first, then the
    // newest. Read-only. indexing: the folders are still being walked.
    juce::var opFindProjects (DawdContext& ctx, const juce::var& cmd)
    {
        auto query = cmd.getProperty ("query", {}).toString().trim().toLowerCase();
        auto words = juce::StringArray::fromTokens (query, true);
        words.removeEmptyStrings();
        const int limit = juce::jlimit (1, 200, (int) cmd.getProperty ("limit", 20));

        bool indexing = false;
        juce::Array<juce::File> dirs;

        for (auto& d : knownProjectDirs (indexing))
            dirs.addIfNotAlreadyThere (juce::File (juce::String (d)));

        // The open projects count even outside the home folder or before the next walk
        const auto active = dirOf (ctx.tree);
        juce::Array<juce::File> open;

        if (ctx.tree)
            open.add (active);

        for (auto& s : ctx.parked)
            if (s.tree)
                open.add (s.tree->projectDir);

        for (auto& d : open)
            dirs.addIfNotAlreadyThere (d);

        struct Hit { int rank; juce::Time modified; juce::File dir; };
        std::vector<Hit> hits;

        for (auto& d : dirs)
        {
            if (! d.getChildFile ("tree.json").existsAsFile())
                continue;   // deleted since the walk

            auto name = d.getFileName().toLowerCase();
            int rank = 1;

            for (auto& w : words)
                if (! name.contains (w))
                    rank = 0;

            if (rank > 0 && query.isNotEmpty() && name.startsWith (query))
                rank = 2;

            if (rank > 0)
                hits.push_back ({ rank, lastChangeOf (d), d });
        }

        std::sort (hits.begin(), hits.end(), [] (const Hit& a, const Hit& b)
        {
            return a.rank != b.rank ? a.rank > b.rank : a.modified > b.modified;
        });

        juce::Array<juce::var> list;

        for (auto& h : hits)
            if (list.size() < limit)
            {
                auto o = new juce::DynamicObject();
                o->setProperty ("name", h.dir.getFileName());
                o->setProperty ("dir", h.dir.getFullPathName());
                o->setProperty ("folder", h.dir.getParentDirectory().getFullPathName());
                o->setProperty ("modified", h.modified.toISO8601 (true));
                o->setProperty ("open", open.contains (h.dir));
                o->setProperty ("active", ctx.tree && h.dir == active);
                list.add (juce::var (o));
            }

        auto res = resultObj (true, { { "projects", list }, { "total", (int) hits.size() } });

        if (indexing)
            res.getDynamicObject()->setProperty ("indexing", true);

        return res;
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

        if (auto step = takeRecordUndo (ctx))   // a recording ends here: its takes are an undo step
            pushUndo (ctx, std::move (*step));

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

        if (ctx.tree && (ctx.tree->editFailed || ctx.tree->treeFailed))
            scheduleAutosave (ctx);   // parked it had no timer to try again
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
                const auto lost = closeLosesChanges (ctx, cmd);
                const auto why = notSaved (*ctx.tree);
                swapWith (ctx, slot);

                if (lost.isNotEmpty())
                    return resultObj (false, { { "error", lost }, { "notSaved", why }, { "project", dir } });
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
