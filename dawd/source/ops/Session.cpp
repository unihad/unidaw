#include "Ops.h"
#include "../EngineHelpers.h"
#include "../OpRegistry.h"

#include "DawdAbout.h"   // generated (CMakeLists.txt): version, source link, third-party licenses

namespace dawd
{
    // Sign of life and clock: agents have none — for timeboxes the
    // local time (ISO) and milliseconds since 1970
    juce::var opPing (DawdContext&, const juce::var&)
    {
        auto now = juce::Time::getCurrentTime();
        return resultObj (true, { { "time", now.toISO8601 (true) }, { "epochMs", now.toMilliseconds() } });
    }

    // Self-description for agents: name, family, mutation — generated from
    // the registry, so new ops need nothing maintained here.
    juce::var opListOps (DawdContext&, const juce::var&)
    {
        juce::Array<juce::var> ops;

        for (auto& def : opTable())
            ops.add (resultObj (true, { { "name", def.name },
                                        { "kind", def.kind },
                                        { "mutating", def.mutating } }));

        return resultObj (true, { { "ops", ops } });
    }

    // License and source code (AGPLv3 § 13: dawd serves the flow UI over the
    // network, users are offered the source code). sourceUrl is set by the
    // build (-DDAWD_SOURCE_URL); empty means: this build names no link.
    // thirdParty is THIRD_PARTY_LICENSES.md at build time, empty without the file.
    juce::var opAbout (DawdContext&, const juce::var&)
    {
        return resultObj (true, { { "name", "unidaw" },
                                  { "appVersion", UNIDAW_VERSION },
                                  { "license", "AGPL-3.0" },
                                  { "licenseName", "GNU Affero General Public License, version 3" },
                                  { "licenseUrl", "https://www.gnu.org/licenses/agpl-3.0.html" },
                                  { "sourceUrl", UNIDAW_SOURCE_URL },
                                  { "thirdParty", juce::String::fromUTF8 ((const char*) dawdThirdPartyLicenses) } });
    }

    juce::var opNewEdit (DawdContext& ctx, const juce::var& cmd)
    {
        // Open tree: close it first like treeClose (current node is
        // saved). Otherwise all following actions would land in the log of the
        // open node, although the engine holds another song (
        // 2026-11-26).
        juce::String treeClosed;

        // newEdit makes a plain edit file without a song tree. Agents took it
        // for "start a new song in <folder>" and got a file named like the
        // folder, without nodes (2026-12-11). A folder or a new path without a
        // file extension is refused before anything changes.
        const auto path = cmd.getProperty ("path", {}).toString();
        const juce::String useTreeSeed = ": newEdit makes a plain edit file without a song tree; "
                                         "to start a song in a folder use treeSeed {dir}";

        if (path.isNotEmpty() && juce::File::isAbsolutePath (path))
        {
            const juce::File target (path);

            if (target.isDirectory())
                return resultObj (false, { { "path", path }, { "error", "path is a folder" + useTreeSeed } });

            if (! target.existsAsFile() && target.getFileExtension().isEmpty())
                return resultObj (false, { { "path", path },
                                           { "error", "path has no file extension (e.g. .tracktionedit)" + useTreeSeed } });
        }

        // Closing would make a parked project active, and the new edit
        // would replace it
        if (! ctx.parked.empty())
            return resultObj (false, { { "error", "other projects are open (listProjects): treeClose them first" } });

        if (ctx.tree)
        {
            treeClosed = ctx.tree->projectDir.getFullPathName();

            if (auto r = opTreeClose (ctx, {}); ! (bool) r.getProperty ("ok", false))
                return r;
        }

        // Takes belong to the edit in which they were recorded
        ctx.recordedTakes.clear();

        ctx.deletedClips.clear();
        ctx.playCursor = -1;

        if (path.isEmpty())
        {
            ctx.edit = te::Edit::createSingleTrackEdit (*ctx.engine);
        }
        else
        {
            auto editFile = juce::File (path);

            if (editFile.existsAsFile())
                ctx.edit = te::loadEditFromFile (*ctx.engine, editFile);
            else
            {
                // New project without a track — tracks come from the
                // recording (numAudioTracks default is 1)
                auto id = te::ProjectItemID::createNewID (te::ProjectID{});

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
            }
        }

        if (ctx.edit != nullptr && path.isNotEmpty())
            bindEditResolver (ctx, juce::File (path));

        if (ctx.edit != nullptr)
        {
            relinkKitSamples (*ctx.edit);
            ensureRouting (*ctx.edit);
            applySectionTempos (*ctx.edit);
            playWarpSources (*ctx.edit);
            renderReversedCopies (*ctx.edit);
        }

        ctx.monitorOn = false;

        // Every answer says what newEdit is not — an agent that wanted a song
        // switches to treeSeed right away
        const juce::String hint = "plain edit without a song tree (no nodes, no tree in the Flow UI); "
                                  "to start a song use treeSeed {dir}, to open one treeOpen {dir}";

        if (treeClosed.isEmpty())
            return resultObj (ctx.edit != nullptr, { { "path", path }, { "hint", hint } });

        return resultObj (ctx.edit != nullptr, { { "path", path }, { "treeClosed", treeClosed },
                                                 { "note", "the open tree was closed first; treeOpen brings it back" },
                                                 { "hint", hint } });
    }

    juce::var opCreateTrack (DawdContext& ctx, const juce::var& cmd)
    {
        auto index = (int) (double) cmd.getProperty ("index", (double) userTracks (*ctx.edit).size());

        // With instrument the track is a MIDI track, even without type
        // (field test 1k); only type audio with it is a contradiction
        const auto type = cmd.getProperty ("type", cmd.hasProperty ("instrument") ? "midi" : "audio").toString();

        // Check before creating — a failure leaves no track behind
        if (cmd.hasProperty ("instrument") && type != "midi")
            return resultObj (false, { { "index", index }, { "error", "instrument needs type midi" } });

        auto track = getOrInsertAudioTrackAt (*ctx.edit, index);

        // Type choice of the UI ("+ MIDI"): a MIDI track is unwired and
        // silent until it is routed through an instrument (Routing.h);
        // an audio track hangs on Main
        if (track != nullptr && type == "midi")
            setTrackType (*ctx.edit, *track, true);

        if (track == nullptr)
            return resultObj (false, { { "index", index }, { "error", "cannot create track" } });

        if (cmd.hasProperty ("name"))
        {
            if (auto err = checkTrackName (*ctx.edit, index, cmd.getProperty ("name", {}).toString()); err.isNotEmpty())
            {
                ctx.edit->deleteTrack (track);
                return resultObj (false, { { "index", index }, { "error", err } });
            }

            renameTrack (*ctx.edit, index, cmd.getProperty ("name", {}).toString());
        }

        // MIDI track with instrument (collect, "+ MIDI"): audible at once —
        // track -> instrument -> Main, as a collect action
        if (cmd.hasProperty ("instrument"))
        {
            auto r = addInstrumentToTrack (ctx, index, cmd);

            if (! (bool) r.getProperty ("ok", false))
            {
                // Track gone again — the command fails completely
                ctx.edit->deleteTrack (track);
                r.getDynamicObject()->setProperty ("index", index);
                return r;
            }

            auto params = new juce::DynamicObject();
            params->setProperty ("track", index);
            params->setProperty ("type", "midi");
            params->setProperty ("instrument", r.getProperty ("instrument", {}));
            params->setProperty ("id", r.getProperty ("id", {}));
            recordNodeAction (ctx, "collect", "createTrack", juce::var (params));
            r.getDynamicObject()->setProperty ("index", index);
            return r;
        }

        return resultObj (true, { { "index", index } });
    }

    // Name a track ("Bass", "Chords"): the group track, its lanes are named
    // along ("Bass.1"); the name counts everywhere as address instead of the index
    // (field test 1d: all tracks were called "Track n"). Undo, no node action.
    juce::var opRenameTrack (DawdContext& ctx, const juce::var& cmd)
    {
        auto tracks = userTracks (*ctx.edit);
        auto index = trackIndexFor (*ctx.edit, cmd.getProperty ("track", {}).toString());

        if (index < 0 || index >= tracks.size())
            return resultObj (false, { { "error", "no such track: " + cmd.getProperty ("track", {}).toString() } });

        auto name = cmd.getProperty ("name", {}).toString().trim();
        auto* group = laneGroupOf (*tracks[index]) != nullptr ? laneGroupOf (*tracks[index]) : tracks[index];
        const int gi = tracks.indexOf (group);

        if (auto err = checkTrackName (*ctx.edit, gi, name); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        renameTrack (*ctx.edit, gi, name);
        saveCurrentEdit (ctx);
        juce::StringArray lanes;

        for (auto* t : userTracks (*ctx.edit))
            if (laneGroupOf (*t) == group)
                lanes.add (t->getName());

        return resultObj (true, { { "track", gi }, { "name", group->getName() }, { "lanes", juce::var (lanes) } });
    }

    namespace
    {
        // Modules only this track feeds: its instrument and the effects of
        // its own chain. A module that another node also feeds stays (shared
        // reverb, shared instrument), and so does everything behind it; the
        // master chain, groups and other tracks are never part of a track.
        juce::StringArray ownModulesOf (te::Edit& edit, const juce::String& self)
        {
            const auto edges = routingEdges (edit);
            const auto feedback = routingFeedbackEdges (edit);
            juce::StringArray own, queue { self };

            while (! queue.isEmpty())
            {
                auto n = queue[0];
                queue.remove (0);

                for (auto& [from, to] : edges)
                    if (from == n && to.startsWithChar ('p') && ! isMasterModule (edit, to) && ! own.contains (to))
                    {
                        own.add (to);
                        queue.add (to);
                    }
            }

            for (bool changed = true; changed;)
            {
                changed = false;

                for (auto* list : { &edges, &feedback })
                    for (auto& [from, to] : *list)
                        if (own.contains (to) && from != self && ! own.contains (from))
                        {
                            own.removeString (to);
                            changed = true;
                        }
            }

            return own;
        }

        juce::var moduleEntry (te::Edit& edit, const juce::String& id)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", id);

            if (auto* m = findModuleTrack (edit, id))
            {
                auto label = moduleLabel (*m);
                auto* p = modulePlugin (*m);
                o->setProperty ("name", label.isNotEmpty() ? label : p != nullptr ? pluginDisplayName (*p) : m->getName());
            }

            return juce::var (o);
        }
    }

    // Delete a track (2026-12-18): the track with its lanes (takes, comp),
    // its freeze audio and the modules only it feeds; edges into it go,
    // shared modules stay. Song marks forget its name. One process action,
    // one undo step.
    juce::var opDeleteTrack (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto tracks = userTracks (edit);
        const auto ref = cmd.getProperty ("track", {});

        if (ref.isVoid())
            return resultObj (false, { { "error", "need track (name or index)" } });

        const int index = ref.isString() ? trackIndexFor (edit, ref.toString()) : (int) ref;

        if (index < 0 || index >= tracks.size())
            return resultObj (false, { { "error", "no such track: " + ref.toString() } });

        auto* track = tracks[index];

        if (auto* group = laneGroupOf (*track))
            return resultObj (false, { { "error", track->getName() + " is a take lane of " + group->getName()
                                                  + juce::String::fromUTF8 (" — deleteTrack deletes whole tracks: {track: \"")
                                                  + group->getName() + "\"}" } });

        const auto name = track->getName();
        const auto self = trackNodeId (edit, *track);
        const juce::String type = isMidiTrack (*track) ? "midi" : "audio";

        // Modules only it feeds go; the ones it also sends to stay (answer: kept)
        const auto own = ownModulesOf (edit, self);
        juce::Array<juce::var> modules, kept;
        juce::StringArray moduleNames, keptIds;

        for (auto& id : own)
        {
            modules.add (moduleEntry (edit, id));
            moduleNames.add (modules.getLast().getProperty ("name", {}).toString());
        }

        for (auto& [from, to] : routingEdges (edit))
            if ((from == self || own.contains (from)) && to.startsWithChar ('p') && ! own.contains (to) && ! keptIds.contains (to)
                && ! isMasterModule (edit, to))
            {
                keptIds.add (to);
                kept.add (moduleEntry (edit, to));
            }

        // Edges into the track (sends onto its input, feedback): their
        // sends sit on other tracks and would point into nothing
        for (auto& [from, to] : routingEdges (edit))
            if (to == self)
                disconnectNodes (edit, from, to);

        for (auto& [from, to] : routingFeedbackEdges (edit))
            if (from == self || to == self)
                disconnectFeedback (edit, from, to);

        for (auto& id : own)
            removePluginModule (edit, id);

        // Lanes, freeze audio, then the track itself
        juce::Array<te::AudioTrack*> doomed;

        for (auto* t : userTracks (edit))
            if (laneGroupOf (*t) == track)
                doomed.add (t);

        const int lanes = doomed.size();

        if (auto* f = freezeTrackOf (edit, *track))
            doomed.add (f);

        doomed.add (track);

        deleteTracks (edit, doomed);
        removeSongMarkTrack (edit, name);

        auto params = new juce::DynamicObject();
        params->setProperty ("track", name);
        params->setProperty ("index", index);
        params->setProperty ("type", type);
        params->setProperty ("modules", juce::var (moduleNames));
        recordNodeAction (ctx, "process", "deleteTrack", juce::var (params));

        return resultObj (true, { { "track", name }, { "index", index }, { "type", type },
                                  { "lanes", lanes }, { "modules", modules }, { "kept", kept } });
    }

    juce::var opListDir (DawdContext&, const juce::var& cmd)
    {
        auto p = cmd.getProperty ("path", {}).toString();
        auto dir = juce::File (p.isEmpty()
                                   ? juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName()
                                   : p);

        if (! dir.isDirectory())
            return resultObj (false, { { "error", "no such dir: " + dir.getFullPathName() } });

        juce::Array<juce::var> dirs, projects;

        for (auto& c : dir.findChildFiles (juce::File::findDirectories, false, "*"))
        {
            if (c.getFileName().startsWithChar ('.'))
                continue;

            dirs.add (c.getFullPathName());

            // Project folders (song tree present) — the UI marks them,
            // browses them on click and opens them on double-click; dirs
            // stays the full list
            if (c.getChildFile ("tree.json").existsAsFile())
                projects.add (c.getFullPathName());
        }

        // Files too, sorted and limited (field test 1g/1h: agents
        // did not find their renders and stems)
        constexpr int maxFiles = 200;
        auto found = dir.findChildFiles (juce::File::findFiles, false, "*");
        found.sort();
        juce::Array<juce::var> files;
        int total = 0;

        for (auto& f : found)
            if (! f.getFileName().startsWithChar ('.') && total++ < maxFiles)
                files.add (f.getFullPathName());

        auto res = resultObj (true, { { "path", dir.getFullPathName() },
                                      { "dirs", dirs },
                                      { "files", files },
                                      { "projects", projects },
                                      { "project", dir.getChildFile ("tree.json").existsAsFile() },
                                      { "parent", dir.getParentDirectory().getFullPathName() } });

        if (total > maxFiles)
            res.getDynamicObject()->setProperty ("filesTotal", total);

        return res;
    }

    juce::var opCreateDir (DawdContext&, const juce::var& cmd)
    {
        auto parent = juce::File (cmd.getProperty ("path", {}).toString());
        auto name = cmd.getProperty ("name", {}).toString().trim();

        if (name.isEmpty() || name.containsChar (juce::File::getSeparatorChar())
            || name.containsChar ('/') || ! parent.isDirectory())
            return resultObj (false, { { "error", "need path and plain name" } });

        auto dir = parent.getChildFile (name);

        if (dir.exists())
            return resultObj (false, { { "error", "already exists: " + dir.getFullPathName() } });

        if (! dir.createDirectory().wasOk())
            return resultObj (false, { { "error", "cannot create: " + dir.getFullPathName() } });

        return resultObj (true, { { "dir", dir.getFullPathName() } });
    }

    // Several commands in one call (agents save round trips): each
    // runs via executeOp — guards, auto-branch, version and event log
    // apply per command. Not transactional: what ran before an error
    // stays. The graph rebuilds only after the batch (the rebuild timer
    // does not fire between the commands).
    juce::var opBatch (DawdContext& ctx, const juce::var& cmd)
    {
        constexpr int maxCommands = 200;
        auto commands = cmd.getProperty ("commands", {});

        if (! commands.isArray() || commands.size() == 0)
            return resultObj (false, { { "error", "commands must be a non-empty array" } });

        if (commands.size() > maxCommands)
            return resultObj (false, { { "error", "too many commands (max " + juce::String (maxCommands) + ")" } });

        auto stopOnError = (bool) cmd.getProperty ("stopOnError", true);
        juce::Array<juce::var> results;
        int failed = -1;

        for (int i = 0; i < commands.size(); ++i)
        {
            auto c = commands[i];
            auto op = c.getProperty ("op", {}).toString();
            juce::var r;

            if (failed >= 0 && stopOnError)
                r = resultObj (false, { { "skipped", true } });
            else if (op.isEmpty())
                r = resultObj (false, { { "error", "missing op" } });
            else if (op == "batch" || op == "quit")
                r = resultObj (false, { { "error", op + " is not allowed in a batch" } });
            else
                r = executeOp (ctx, op, c);

            if (auto* o = r.getDynamicObject())
                o->setProperty ("op", op);

            if (! (bool) r.getProperty ("ok", false) && failed < 0)
                failed = i;

            results.add (r);
        }

        return resultObj (failed < 0, { { "results", results }, { "failed", failed }, { "stopOnError", stopOnError } });
    }

    juce::var opQuit (DawdContext& ctx, const juce::var&)
    {
        flushAutosave (ctx);
        juce::MessageManager::getInstance()->stopDispatchLoop();
        return resultObj (true);
    }
}
