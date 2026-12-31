#include "Ops.h"
#include "../ExternalMidi.h"
#include "../Origins.h"
#include "../EngineHelpers.h"
#include "../ClipLevel.h"
#include "../InstrumentLayers.h"

// Freeze/flatten (family processing): render a track with its own chain into a
// file and play the audio instead of the chain; saves the CPU
// of heavy plugins. Not via the engine's freeze point: it freezes
// plugins on the track itself, in dawd the chain sits on module tracks
// behind AuxSends (the engine refuses that as "connected to other tracks"),
// and it renders via renderToFile, which needs the progress bar when headless.
//
// Frozen: the audio sits on a hidden freeze track that runs into the
// group track (like a lane; mute and solo apply too), the clips
// of the track and its lanes are muted, the racks of the chain are off. The audio
// runs through the switched-off chain (buses, fader, sends stay); the
// tap while rendering sits behind the plugin of the last module, before
// fader and sends; fader, pan and sends behind the chain stay live.
namespace dawd
{
    namespace
    {
        const juce::Identifier frozenOffProp ("dawdFrozenOff");    // plugin/clip that the freeze switches off: ItemID of the group track

        struct Target
        {
            te::AudioTrack* group = nullptr;
            int index = -1;
            juce::Array<te::AudioTrack*> members;   // group and its lanes
        };

        // Track from the command; a lane means its group
        juce::String findTarget (te::Edit& edit, const juce::var& cmd, Target& t)
        {
            auto tracks = userTracks (edit);
            const int i = (int) (double) cmd.getProperty ("track", -1.0);

            if (! cmd.hasProperty ("track"))
                return "need track";

            if (i < 0 || i >= tracks.size())
                return "no such track: " + juce::String (i);

            t.group = laneGroupOf (*tracks[i]) != nullptr ? laneGroupOf (*tracks[i]) : tracks[i];
            t.index = tracks.indexOf (t.group);
            t.members.add (t.group);

            for (auto* x : tracks)
                if (laneGroupOf (*x) == t.group)
                    t.members.add (x);

            return {};
        }

        juce::String who (const Target& t)
        {
            return "track " + juce::String (t.index) + " (" + t.group->getName() + ")";
        }

        // Armed like state.armed: an input targets the track or a lane
        bool isArmed (DawdContext& ctx, const Target& t)
        {
            auto tracks = userTracks (*ctx.edit);

            for (auto& inp : enumerateInputs (ctx))
                if (auto* idx = inp.getProperty ("tracks", {}).getArray())
                    for (auto& i : *idx)
                        if (t.members.contains (tracks[(int) (double) i]))
                            return true;

            return false;
        }

        // Chain that can be frozen: own modules (only this track
        // feeds them), in order, the only output of the track. Behind the
        // last module everything is free (sends, branching, level); before it
        // not, because the frozen audio runs through there later.
        juce::String freezableChain (te::Edit& edit, const Target& t, juce::StringArray& chain)
        {
            juce::StringArray complex, sends;
            chain = ownChainOf (edit, "t" + juce::String (t.index), complex, sends);

            if (chain.isEmpty())
                return who (t) + " has no own plugin chain to freeze (modules shared with other tracks are not frozen)";

            // Input from another node (edge X -> t<i>): the render would miss it
            // and afterwards it would pass the switched-off chain unprocessed
            juce::StringArray feeders;

            for (auto& [from, to] : routingEdges (edit))
                if (to == "t" + juce::String (t.index))
                    feeders.add (from);

            if (! feeders.isEmpty())
                return who (t) + " gets input from " + feeders.joinIntoString (", ")
                       + juce::String::fromUTF8 (" — freeze needs a track without input (disconnect it first)");

            if (! sends.isEmpty())
                return who (t) + " also goes to " + sends.joinIntoString (", ")
                       + juce::String::fromUTF8 (" — freeze needs its chain as the only output");

            const auto exit = chain[chain.size() - 1];

            for (auto& x : complex)
            {
                const bool afterChain = ((x.startsWith ("send after ") || x.startsWith ("branch after ")) && x.endsWith (" " + exit))
                                     || x.startsWith ("level " + exit + " >");

                if (! afterChain)
                    return who (t) + " can not be frozen: " + x
                           + juce::String::fromUTF8 (" (freeze needs a straight chain without feedback; sends and levels after its last module are fine)");
            }

            return {};
        }

        // Tap behind the rack of the last module to main: for the duration
        // of the render a send there, the edges of the module and the fader
        // of the track off (if it sits before the chain, it acts frozen after it).
        // Only the clips of the track sound (allowedClips as with the stems).
        juce::String captureChain (DawdContext& ctx, const Target& t, te::AudioTrack& exit, const juce::File& dest,
                                   double sampleRate, double length)
        {
            auto& edit = *ctx.edit;
            te::Renderer::Parameters r (edit);
            r.destFile = dest;
            r.audioFormat = ctx.engine->getAudioFileFormatManager().getWavFormat();
            r.bitDepth = 32;
            r.sampleRateForAudio = sampleRate;
            r.blockSizeForAudio = 512;
            r.canRenderInMono = false;
            r.checkNodesForAudio = false;
            r.ditheringEnabled = false;
            r.tracksToDo.setRange (0, (int) te::getAllTracks (edit).size(), true);
            r.time = { 0_tp, te::TimePosition::fromSeconds (length) };

            for (auto* m : t.members)
                for (auto* c : m->getClips())
                    r.allowedClips.add (c);

            juce::Array<te::Plugin*> off;
            auto disable = [&off] (te::Plugin* p)
            {
                if (p != nullptr && p->isEnabled())
                {
                    p->setEnabled (false);
                    off.add (p);
                }
            };

            for (auto* p : exit.pluginList.getPlugins())
                if (dynamic_cast<te::AuxSendPlugin*> (p) != nullptr)
                    disable (p);

            if (auto* fader = faderTrackOf (edit, *t.group))
                disable (fader->getVolumePlugin());

            juce::ValueTree send (te::IDs::PLUGIN);
            send.setProperty (te::IDs::type, te::AuxSendPlugin::xmlTypeName, nullptr);
            send.setProperty (te::IDs::busNum, 0, nullptr);   // Main
            // Behind the clip level of a MIDI track (ClipLevel.h) when the instrument is the exit
            auto tapAt = exit.pluginList.indexOf (moduleRackOf (exit)) + 1;

            if (dynamic_cast<ClipLevelPlugin*> (exit.pluginList[tapAt]) != nullptr)
                ++tapAt;

            auto tap = exit.pluginList.insertPlugin (send, tapAt);

            if (auto* s = dynamic_cast<te::AuxSendPlugin*> (tap.get()))
                s->setGainDb (0.0f);

            const juce::ScopeGuard restore { [&]
            {
                if (tap != nullptr)
                    tap->deleteFromParent();

                for (auto* p : off)
                    p->setEnabled (true);
            } };

            if (tap == nullptr)
                return "cannot tap the chain";

            return renderWithParams (ctx, r);
        }

        // Reverse: freeze track gone, clips and racks as before
        void unfreeze (te::Edit& edit, const Target& t)
        {
            const auto owner = t.group->itemID.toString();

            if (auto* ft = freezeTrackOf (edit, *t.group))
                edit.deleteTrack (ft);

            for (auto* p : te::getAllPlugins (edit, false))
                if (p->state.getProperty (frozenOffProp).toString() == owner)
                {
                    p->state.removeProperty (frozenOffProp, nullptr);
                    p->setEnabled (true);
                }

            removeFreezeBypass (*t.group);

            for (auto* m : t.members)
                for (auto* c : m->getClips())
                    if (c->state.getProperty (frozenOffProp).toString() == owner)
                    {
                        c->state.removeProperty (frozenOffProp, nullptr);
                        c->setMuted (false);
                    }
        }

        juce::Array<juce::var> idList (const juce::StringArray& ids)
        {
            juce::Array<juce::var> a;

            for (auto& id : ids)
                a.add (id);

            return a;
        }
    }

    // freezeTrack {track, on?}: on (default) freezes, on: false unfreezes.
    // One action on the node (process), undo like any op.
    juce::var opFreezeTrack (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        Target t;

        if (auto err = findTarget (edit, cmd, t); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        const bool on = (bool) cmd.getProperty ("on", true);
        const bool frozen = freezeTrackOf (edit, *t.group) != nullptr;
        auto params = new juce::DynamicObject();
        params->setProperty ("track", t.index);
        params->setProperty ("on", on);

        if (! on)
        {
            if (! frozen)
                return resultObj (false, { { "error", who (t) + " is not frozen" } });

            unfreeze (edit, t);
            recordNodeAction (ctx, "process", "freezeTrack", juce::var (params));
            return resultObj (true, { { "track", t.index }, { "name", t.group->getName() }, { "on", false } });
        }

        if (frozen)
            return resultObj (false, { { "error", who (t) + " is already frozen" } });

        // Armed track: refused, nothing changed (decision 2026-10-24)
        if (isArmed (ctx, t))
            return resultObj (false, { { "error", who (t) + " is armed for recording; disarm it first (armTrack {track, on: false})" } });

        if (externalMidiOf (edit, *t.group) != nullptr)
            return resultObj (false, { { "error", who (t) + juce::String::fromUTF8 (" plays an external MIDI device: there is no sound to freeze — "
                                                                                   "record the audio output of the device onto an audio track") } });

        juce::StringArray chain;

        if (auto err = freezableChain (edit, t, chain); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        auto* exit = findModuleTrack (edit, chain[chain.size() - 1]);

        if (exit == nullptr || moduleRackOf (*exit) == nullptr)
            return resultObj (false, { { "error", "module " + chain[chain.size() - 1] + " has no rack" } });

        const double length = edit.getLength().inSeconds();

        if (length <= 0.0)
            return resultObj (false, { { "error", who (t) + " has nothing to freeze (the song is empty)" } });

        auto editFile = editFilePath (edit);
        auto dir = (editFile != juce::File() ? editFile.getParentDirectory() : juce::File::getCurrentWorkingDirectory()).getChildFile ("freeze");
        auto dest = dir.getChildFile (juce::File::createLegalFileName (t.group->getName()) + "-"
                                      + juce::String (juce::Time::currentTimeMillis()) + ".wav");
        const double rate = freezeSampleRate (ctx);
        const auto started = juce::Time::getMillisecondCounterHiRes();

        if (auto err = captureChain (ctx, t, *exit, dest, rate, length); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        // Licence block: the audio comes from the material of the track
        recordOrigins (dest, soundingOrigins (edit, 0.0, length, userTracks (edit).indexOf (t.group)));

        const double renderSec = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
        auto* ft = addFreezeTrack (edit, *t.group);

        if (ft == nullptr)
            return resultObj (false, { { "error", "cannot create the freeze track" } });

        te::AudioFile audioFile (*ctx.engine, dest);
        ft->insertWaveClip ("freeze", dest, { { 0_tp, te::TimePosition::fromSeconds (length) }, {} }, false);
        ctx.engine->getAudioFileManager().validateFile (audioFile, true);   // like insertAudioClip: otherwise the first playback is silent

        const auto owner = t.group->itemID.toString();

        for (auto* m : t.members)
            for (auto* c : m->getClips())
                if (! c->isMuted())
                {
                    c->setMuted (true);
                    c->state.setProperty (frozenOffProp, owner, nullptr);
                }

        for (auto& id : chain)
            if (auto* mt = findModuleTrack (edit, id))
                if (auto* rack = moduleRackOf (*mt); rack != nullptr && rack->isEnabled())
                {
                    rack->setEnabled (false);
                    rack->state.setProperty (frozenOffProp, owner, nullptr);
                }

        // Instrument layers: the audio would run through every one of them.
        // Their filters let none through, it goes straight into the sum
        if (auto stack = layerStackOf (edit, "t" + juce::String (t.index)))
        {
            for (auto& id : stack->ids())
                if (auto* mt = findModuleTrack (edit, id))
                    ensureLayerFilter (*mt);

            addFreezeBypass (edit, *t.group, stack->sum);
        }

        recordNodeAction (ctx, "process", "freezeTrack", juce::var (params));
        return resultObj (true, { { "track", t.index }, { "name", t.group->getName() }, { "on", true },
                                  { "chain", idList (chain) }, { "file", dest.getFullPathName() },
                                  { "length", length }, { "sampleRate", rate }, { "renderSec", std::round (renderSec * 1000.0) / 1000.0 } });
    }

    // flattenTrack {track}: the freeze becomes final; the audio lies as a
    // normal clip on the track (now audio), the modules of the chain and the
    // material (clips of the track and its lanes) are gone, the track goes
    // where the last module went (same levels and sends). The
    // fader moves along. Way back: undo or the parent node.
    juce::var opFlattenTrack (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        Target t;

        if (auto err = findTarget (edit, cmd, t); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        auto* ft = freezeTrackOf (edit, *t.group);

        if (ft == nullptr)
            return resultObj (false, { { "error", who (t) + " is not frozen (freezeTrack first)" } });

        juce::StringArray chain, complex, sends;
        chain = ownChainOf (edit, "t" + juce::String (t.index), complex, sends);

        if (chain.isEmpty())
            return resultObj (false, { { "error", who (t) + " has no chain" } });

        const auto exitNode = findRouteNode (edit, chain[chain.size() - 1]);
        struct Out { juce::String to; double level; bool send; };
        std::vector<Out> outs;

        for (auto& to : targetsOf (edit, exitNode))
            outs.push_back ({ to, edgeLevel (edit, exitNode.id, to), isSendEdge (edit, exitNode.id, to) });

        const auto gid = "t" + juce::String (t.index);

        for (auto* m : t.members)
        {
            juce::Array<te::Clip*> clips;

            for (auto* c : m->getClips())
                clips.add (c);

            for (auto* c : clips)
                c->removeFromParent();
        }

        juce::Array<te::Clip*> frozenClips;

        for (auto* c : ft->getClips())
            frozenClips.add (c);

        int moved = 0;

        for (auto* c : frozenClips)
            if (c->moveTo (*t.group))
                ++moved;

        edit.deleteTrack (ft);

        for (auto& id : chain)
            removePluginModule (edit, id);

        for (auto* m : t.members)
            setTrackType (edit, *m, false);

        juce::Array<juce::var> routes;

        for (auto& o : outs)
            if (connectNodes (edit, gid, o.to, o.level, o.send).isEmpty())
                routes.add (o.to);

        auto params = new juce::DynamicObject();
        params->setProperty ("track", t.index);
        recordNodeAction (ctx, "process", "flattenTrack", juce::var (params));

        return resultObj (true, { { "track", t.index }, { "name", t.group->getName() }, { "removed", idList (chain) },
                                  { "clips", moved }, { "routes", routes } });
    }

    double freezeSampleRate (DawdContext& ctx)
    {
        const auto rate = ctx.engine->getDeviceManager().getSampleRate();

        for (auto ok : { 44100.0, 48000.0, 88200.0, 96000.0 })
            if (std::abs (rate - ok) < 1.0)
                return ok;

        return 44100.0;
    }

    juce::String frozenTrackError (DawdContext& ctx, int trackIndex)
    {
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size() || freezeTrackOf (*ctx.edit, *tracks[trackIndex]) == nullptr)
            return {};

        return "track " + juce::String (trackIndex) + " (" + tracks[trackIndex]->getName()
               + ") is frozen; unfreeze it first (freezeTrack {track, on: false})";
    }
}
