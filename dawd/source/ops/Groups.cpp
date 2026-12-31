#include "Ops.h"
#include "../Automation.h"
#include "../EngineHelpers.h"

// Groups (submix): several tracks share fader, mute, solo and their own
// chain. A group is a node of the routing matrix ("g<N>", a bus like
// Main, Routing.h); the members run in via normal edges, the
// group runs on via edges (own chain, Main). Membership and chain
// dawd reads from the graph — no second data store. No folder/submix
// of the engine: that sums the track outputs, in dawd all
// signals run via AuxSends (the outputs park in the void track).
namespace dawd
{
    namespace
    {
        juce::String trackLabel (te::Edit& edit, int i)
        {
            auto tracks = userTracks (edit);
            return "track " + juce::String (i) + (i >= 0 && i < tracks.size() ? " (" + tracks[i]->getName() + ")" : juce::String());
        }

        juce::String groupLabel (te::AudioTrack& g, const juce::String& id)
        {
            return id + " (" + moduleLabel (g) + ")";
        }

        // Track from the command (index or name); a lane means its track
        int trackFrom (te::Edit& edit, const juce::var& v)
        {
            auto tracks = userTracks (edit);
            auto i = v.isString() ? trackIndexFor (edit, v.toString()) : v.isVoid() ? -1 : (int) (double) v;

            if (i < 0 || i >= tracks.size())
                return -1;

            if (auto* g = laneGroupOf (*tracks[i]))
                i = tracks.indexOf (g);

            return i;
        }

        using Moves = std::vector<std::pair<juce::String, juce::String>>;

        // Which end edges of a track move: on entering all (Main,
        // master chain, other group) except those that already run into
        // target; on leaving (leave) those into a group. target "" = a
        // new group. Modules on the way that also feed other tracks
        // (shared instrument) move along — the others must then be in
        // allowed. Check first, then change: errors before side effects.
        juce::String planMoves (te::Edit& edit, int track, const juce::String& target, bool leave,
                                const juce::Array<int>& allowed, Moves& moves)
        {
            const auto id = "t" + juce::String (track);
            auto path = groupPathOf (edit, id);

            if (path.exits.empty())
                return trackLabel (edit, track) + juce::String::fromUTF8 (" does not reach main — route it first (pickInstrument or connect), then group it");

            auto tracks = userTracks (edit);

            for (int j = 0; j < tracks.size(); ++j)
            {
                if (j == track || allowed.contains (j) || laneGroupOf (*tracks[j]) != nullptr)
                    continue;

                auto other = groupPathOf (edit, "t" + juce::String (j));

                for (auto& n : path.nodes)
                    if (n != id && other.nodes.contains (n))
                        return n + " is shared by " + trackLabel (edit, track) + " and " + trackLabel (edit, j)
                               + juce::String::fromUTF8 (" — group them together (createGroup tracks) or give each its own plugin (linkPlugin)");
            }

            for (auto& [from, to] : path.exits)
                if (to != target && (! leave || to.startsWithChar ('g')))
                    moves.push_back ({ from, to });

            if (moves.empty())
                return leave ? trackLabel (edit, track) + " is in no group"
                             : trackLabel (edit, track) + " is already in " + target;

            // Loop: the group already runs (via its chain) through the
            // path of the track
            if (! leave && target.isNotEmpty())
                for (auto& [from, to] : moves)
                    if (auto err = edgeError (edit, findRouteNode (edit, from), findRouteNode (edit, target)); err.isNotEmpty())
                        return from + " > " + target + ": " + err;

            return {};
        }

        juce::String applyMoves (te::Edit& edit, const Moves& moves, const juce::String& target)
        {
            for (auto& [from, to] : moves)
            {
                const auto level = edgeLevel (edit, from, to);
                disconnectNodes (edit, from, to);

                if (! targetsOf (edit, findRouteNode (edit, from)).contains (target))
                    if (auto err = connectNodes (edit, from, target, level); err.isNotEmpty())
                        return from + " > " + target + ": " + err;
            }

            return {};
        }

        bool allSoloed (te::Edit& edit, const juce::Array<int>& members)
        {
            auto tracks = userTracks (edit);
            bool all = ! members.isEmpty();

            for (auto i : members)
                all = all && tracks[i]->isSolo (false);

            return all;
        }

        juce::Array<juce::var> intList (const juce::Array<int>& xs)
        {
            juce::Array<juce::var> out;

            for (auto x : xs)
                out.add (x);

            return out;
        }
    }

    // Fields of a group for timeline and mixer: name, fader, pan, mute
    // (listening aid), solo (= all members solo), members, chain, targets
    juce::var groupInfo (te::Edit& edit, const juce::String& id)
    {
        auto& g = *findGroupTrack (edit, id);
        auto* fader = groupFaderOf (edit, g);
        auto* vol = fader != nullptr ? fader->getVolumePlugin() : nullptr;
        auto members = groupMembers (edit, id, false);
        juce::StringArray complex, sends;
        juce::Array<juce::var> chain, targets;

        for (auto& p : ownChainOf (edit, id, complex, sends))
            chain.add (p);

        for (auto& to : targetsOf (edit, findRouteNode (edit, id)))
            targets.add (to);

        auto o = resultObj (true, { { "id", id },
                                    { "name", moduleLabel (g) },
                                    { "members", intList (members) },
                                    { "volumeDb", vol != nullptr ? std::round (faderSetDb (*vol) * 100.0) / 100.0 : 0.0 },
                                    { "pan", vol != nullptr ? std::round (faderSetPan (*vol) * 1000.0) / 1000.0 : 0.0 },
                                    { "mute", g.isMuted (false) },
                                    { "solo", allSoloed (edit, groupMembers (edit, id, true)) },
                                    { "chain", chain },
                                    { "targets", targets } });

        o.getDynamicObject()->removeProperty ("ok");

        if (fader != nullptr && fader != &g)
            o.getDynamicObject()->setProperty ("fader", faderIdOf (edit, *fader));   // behind the group's chain

        return o;
    }

    juce::Array<juce::var> groupList (te::Edit& edit)
    {
        juce::Array<juce::var> list;

        for (auto& id : groupIds (edit))
            list.add (groupInfo (edit, id));

        return list;
    }

    juce::String groupOfTrack (te::Edit& edit, int track)
    {
        auto groups = groupPathOf (edit, "t" + juce::String (track)).groups;
        return groups.isEmpty() ? juce::String() : groups[0];
    }

    // createGroup {name?, tracks?}: new group bus into the input of Main
    // (or the master chain); the tracks run into the group instead of Main
    // (edge levels stay, sends stay sends — they bypass the group
    // like in any mixing desk)
    juce::var opCreateGroup (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto name = cmd.getProperty ("name", {}).toString().trim();

        if (name.isEmpty())
            for (int n = 1; name.isEmpty() || findGroupTrack (edit, name) != nullptr; ++n)
                name = "Group " + juce::String (n);

        if (auto err = checkModuleLabel (edit, {}, name); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        juce::Array<int> members;

        if (cmd.hasProperty ("tracks"))
        {
            auto* arr = cmd.getProperty ("tracks", {}).getArray();

            if (arr == nullptr)
                return resultObj (false, { { "error", "tracks must be a list" } });

            for (auto& v : *arr)
            {
                auto i = trackFrom (edit, v);

                if (i < 0)
                    return resultObj (false, { { "error", "no such track: " + v.toString() } });

                members.addIfNotAlreadyThere (i);
            }
        }

        std::vector<Moves> plans (members.size());

        for (int k = 0; k < members.size(); ++k)
            if (auto err = planMoves (edit, members[k], {}, false, members, plans[k]); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

        auto id = addGroupBus (edit, name);

        if (id.isEmpty())
            return resultObj (false, { { "error", "insert failed" } });

        connectNodes (edit, id, mainEntry (edit));

        for (auto& plan : plans)
            if (auto err = applyMoves (edit, plan, id); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

        auto params = new juce::DynamicObject();
        params->setProperty ("group", id);
        params->setProperty ("name", name);
        params->setProperty ("tracks", intList (members));
        recordNodeAction (ctx, "process", "createGroup", juce::var (params));

        return resultObj (true, { { "group", id }, { "name", name }, { "members", intList (members) } });
    }

    // setGroup {track, group}: track into a group (also out of another
    // one); group "" or null takes it out — it then runs again
    // into the input of Main
    juce::var opSetGroup (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;

        if (! cmd.hasProperty ("track"))
            return resultObj (false, { { "error", "need track" } });

        if (! cmd.hasProperty ("group"))
            return resultObj (false, { { "error", juce::String::fromUTF8 ("need group (\"\" or null takes the track out of its group)") } });

        auto track = trackFrom (edit, cmd.getProperty ("track", {}));

        if (track < 0)
            return resultObj (false, { { "error", "no such track: " + cmd.getProperty ("track", {}).toString() } });

        const auto ref = cmd.getProperty ("group", {}).toString().trim();
        const bool leave = ref.isEmpty();
        auto target = leave ? mainEntry (edit) : groupIdFor (edit, ref);

        if (target.isEmpty())
            return resultObj (false, { { "error", "no such group: " + ref } });

        Moves moves;

        if (auto err = planMoves (edit, track, target, leave, {}, moves); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (auto err = applyMoves (edit, moves, target); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        auto params = new juce::DynamicObject();
        params->setProperty ("track", track);
        params->setProperty ("group", leave ? juce::String() : target);
        recordNodeAction (ctx, "process", "setGroup", juce::var (params));

        auto now = groupOfTrack (edit, track);
        return resultObj (true, { { "track", track }, { "group", now.isEmpty() ? juce::var() : juce::var (now) } });
    }

    // removeGroup {group}: the group dissolves — the members run
    // where the group ran (level: edge in x edge out x
    // group fader, at most 100 %); its chain stays as a shared
    // module
    juce::var opRemoveGroup (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        const auto ref = cmd.getProperty ("group", {}).toString();
        auto* g = findGroupTrack (edit, ref);

        if (g == nullptr)
            return resultObj (false, { { "error", "no such group: " + ref } });

        const auto id = groupIdFor (edit, ref);
        const auto name = moduleLabel (*g);
        auto* fader = groupFaderOf (edit, *g);
        auto* vol = fader != nullptr ? fader->getVolumePlugin() : nullptr;
        const double gain = vol != nullptr ? juce::Decibels::decibelsToGain ((double) vol->getVolumeDb(), -100.0) : 1.0;
        const double pan = vol != nullptr ? (double) vol->getPan() : 0.0;

        // Curve and modifier on the group fader are lost with the bus
        // (2026-10-24, A1): the answer says so
        juce::StringArray lostAutomation;

        for (auto key : { "volume", "pan" })
        {
            auto t = findAutomationTarget (edit, id + "." + key);

            if (t.error.isNotEmpty() || t.bindings.empty())
                continue;

            juce::StringArray what;

            if (t.bindings.front().param->getCurve().getNumPoints() > 0)
                what.add ("curve");

            if (! describeModifier (t).isVoid())
                what.add ("modifier");

            if (! what.isEmpty())
                lostAutomation.add (id + "." + key + " (" + what.joinIntoString (", ") + ")");
        }

        std::vector<std::pair<juce::String, double>> ins, outs;

        for (auto& [from, to] : routingEdges (edit))
        {
            if (to == id)
                ins.push_back ({ from, edgeLevel (edit, from, to) });

            if (from == id)
                outs.push_back ({ to, edgeLevel (edit, from, to) });
        }

        removeGroupBus (edit, id);
        juce::Array<juce::var> bridged;
        juce::StringArray warnings;
        bool clipped = false;

        for (auto& [from, inLevel] : ins)
            for (auto& [to, outLevel] : outs)
            {
                const auto want = inLevel * outLevel * gain;
                clipped = clipped || want > 1.0001;
                const auto err = connectNodes (edit, from, to, juce::jlimit (0.0, 1.0, want));

                if (err.isEmpty())
                    bridged.add (from + juce::String::fromUTF8 (" → ") + to);
                else if (err != "already connected")
                    warnings.add (from + " can not go to " + to + " (" + err + ")");
            }

        if (outs.empty() && ! ins.empty())
            warnings.add (juce::String::fromUTF8 ("the group had no output — its members are silent now (connect them)"));

        if (clipped)
            warnings.add (juce::String::fromUTF8 ("the group fader was above 0 dB — the members are quieter now (edge levels end at 100 %)"));

        if (std::abs (pan) > 0.001)
            warnings.add ("the group pan (" + juce::String (pan, 2) + ") is gone");

        if (! lostAutomation.isEmpty())
            warnings.add ("the group automation is gone: " + lostAutomation.joinIntoString (", "));

        auto params = new juce::DynamicObject();
        params->setProperty ("group", id);
        params->setProperty ("name", name);
        recordNodeAction (ctx, "process", "removeGroup", juce::var (params));

        auto res = resultObj (true, { { "group", id }, { "name", name }, { "reconnected", bridged } });

        if (! warnings.isEmpty())
            res.getDynamicObject()->setProperty ("warning", warnings.joinIntoString ("; "));

        return res;
    }

    // groupMix {group, volumeDb?, pan?, mute?, solo?, name?}: the channel strip of the
    // group. Fader behind the group's chain (like for tracks); mute and
    // solo are listening aids like in trackMix (decision 2026-10-20) — solo
    // switches all members to solo (also those of nested groups)
    juce::var opGroupMix (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        const auto ref = cmd.getProperty ("group", {}).toString();
        auto* g = findGroupTrack (edit, ref);

        if (g == nullptr)
            return resultObj (false, { { "error", "no such group: " + ref } });

        const auto id = groupIdFor (edit, ref);
        const auto name = cmd.getProperty ("name", {}).toString().trim();

        if (cmd.hasProperty ("name"))
        {
            if (name.isEmpty())
                return resultObj (false, { { "error", "name must not be empty" } });

            if (auto err = checkModuleLabel (edit, id, name); err.isNotEmpty())
                return resultObj (false, { { "error", err } });
        }

        auto db = (double) cmd.getProperty ("volumeDb", 0.0);
        auto pan = (double) cmd.getProperty ("pan", 0.0);

        if (cmd.hasProperty ("volumeDb") && (db < -100.0 || db > 6.0))
            return resultObj (false, { { "error", "volumeDb must be -100..6 (engine fader)" } });

        if (cmd.hasProperty ("pan") && (pan < -1.0 || pan > 1.0))
            return resultObj (false, { { "error", "pan must be -1..1" } });

        auto* fader = groupFaderOf (edit, *g);
        auto* vol = fader != nullptr ? fader->getVolumePlugin() : nullptr;

        if (vol == nullptr && (cmd.hasProperty ("volumeDb") || cmd.hasProperty ("pan")))
            return resultObj (false, { { "error", "group has no volume" } });

        if (cmd.hasProperty ("mute"))
            listenMute (ctx, *g, (bool) cmd.getProperty ("mute", false));

        if (cmd.hasProperty ("solo"))
        {
            auto tracks = userTracks (edit);

            for (auto i : groupMembers (edit, id, true))
                tracks[i]->setSolo ((bool) cmd.getProperty ("solo", false));
        }

        if (cmd.hasProperty ("volumeDb"))
            vol->setVolumeDb ((float) db);

        if (cmd.hasProperty ("pan"))
            vol->setPan ((float) pan);

        if (cmd.hasProperty ("name"))
            setModuleLabel (*g, name);

        auto res = groupInfo (edit, id);
        res.getDynamicObject()->setProperty ("ok", true);
        res.getDynamicObject()->setProperty ("group", id);

        if ((bool) cmd.getProperty ("mute", false) || (bool) cmd.getProperty ("solo", false))
            res.getDynamicObject()->setProperty ("note", juce::String::fromUTF8 ("mute and solo are listening aids for playback only — render, analyze and the other measurements ignore them; "
                                                                                 "to change the mix use volumeDb or the routing"));

        return res;
    }
}
