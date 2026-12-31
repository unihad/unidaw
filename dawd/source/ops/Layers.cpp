#include "Ops.h"
#include "../InstrumentLayers.h"
#include "../Routing.h"

// Instrument layers of a MIDI track (InstrumentLayers.h, ARCHITECTURE.md,
// instrument layers): addLayer puts a further instrument next to the one the
// track plays, setLayer sets what a layer plays, removeLayer takes one out
namespace dawd
{
    namespace
    {
        juce::var fail (const juce::String& error)
        {
            return resultObj (false, { { "error", error } });
        }

        std::optional<LayerStack> stackWith (te::Edit& edit, const juce::String& id)
        {
            for (auto& s : layerStacks (edit))
                if (s.contains (id))
                    return s;

            return {};
        }

        juce::var idList (const juce::StringArray& ids)
        {
            juce::Array<juce::var> a;

            for (auto& id : ids)
                a.add (id);

            return a;
        }

        juce::var settingsVar (te::AudioTrack& module)
        {
            auto* o = new juce::DynamicObject();
            auto* f = layerFilterOf (module);
            (f != nullptr ? f->getSettings() : LayerSettings()).writeTo (*o);
            return juce::var (o);
        }

        // The place of the first layer: the only instrument of the track, in
        // its own chain, fed by one node ("" or the error)
        juce::String singleInstrument (te::Edit& edit, te::AudioTrack& track, const juce::String& trackId,
                                       juce::String& instrument, juce::String& feeder)
        {
            juce::StringArray complex, sends;
            auto prev = trackId;

            for (auto& id : ownChainOf (edit, trackId, complex, sends))
            {
                if (findRouteNode (edit, id).cls == "instrument")
                {
                    instrument = id;
                    feeder = prev;
                    break;
                }

                prev = id;
            }

            if (instrument.isEmpty())
            {
                auto played = instrumentsOf (edit, track);

                if (played.isEmpty())
                    return track.getName() + juce::String::fromUTF8 (" has no instrument yet — pick the first one (pickInstrument {track, instrument}), then add layers");

                return "the instrument " + played[0] + " of " + track.getName()
                       + juce::String::fromUTF8 (" also plays other tracks — a layer needs one that only this track plays (pickInstrument)");
            }

            for (auto& to : targetsOf (edit, findRouteNode (edit, feeder)))
                if (to != instrument && findRouteNode (edit, to).cls == "instrument")
                    return track.getName() + " already plays " + to + " next to " + instrument
                           + juce::String::fromUTF8 (" in the routing matrix — disconnect it first (disconnect {from, to}), then add it as a layer");

            return {};
        }

        // Sum behind the only instrument: it takes over the outputs with
        // their levels, sends stay sends
        juce::String buildStack (te::Edit& edit, const juce::String& instrument, juce::String& sum)
        {
            juce::ValueTree state (te::IDs::PLUGIN);
            state.setProperty (te::IDs::type, LayerSumPlugin::xmlTypeName, nullptr);
            sum = addPluginModule (edit, state, "audioFx");

            if (sum.isEmpty())
                return "insert failed";

            for (auto& to : targetsOf (edit, findRouteNode (edit, instrument)))
            {
                const auto level = edgeLevel (edit, instrument, to);
                const auto send = isSendEdge (edit, instrument, to);
                disconnectNodes (edit, instrument, to);

                if (auto err = connectNodes (edit, sum, to, level, send); err.isNotEmpty())
                    return err;
            }

            ensureLayerFilter (*findModuleTrack (edit, instrument));
            return connectNodes (edit, instrument, sum);
        }
    }

    // addLayer {track, name, format?, uid?, label?, lowKey?, highKey?,
    // lowVelocity?, highVelocity?, transpose?, on?, volumeDb?, pan?}
    juce::var opAddLayer (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto tracks = userTracks (edit);
        const int index = (int) (double) cmd.getProperty ("track", -1.0);

        if (index < 0 || index >= tracks.size())
            return fail ("no such track: " + juce::String (index));

        auto& track = *tracks[index];

        if (laneGroupOf (track) != nullptr)
            return fail ("add the layer on the group track, not a lane");

        if (! isMidiTrack (track))
            return fail ("not a MIDI track (createTrack {type: 'midi'} makes one)");

        LayerSettings settings;

        if (auto err = settings.readFrom (cmd); err.isNotEmpty())
            return fail (err);

        const auto label = cmd.getProperty ("label", {}).toString().trim();

        if (auto err = checkModuleLabel (edit, {}, label); err.isNotEmpty())
            return fail (err);

        const auto trackId = "t" + juce::String (index);
        const auto stack = layerStackOf (edit, trackId);
        juce::String first, feeder, sum;

        if (stack)
        {
            feeder = stack->feeder;
            sum = stack->sum;
        }
        else if (auto err = singleInstrument (edit, track, trackId, first, feeder); err.isNotEmpty())
            return fail (err);

        auto res = addInstrumentModule (ctx, cmd.getProperty ("name", {}).toString(), cmd.getProperty ("format", {}).toString(),
                                        cmd.getProperty ("uid", {}).toString());

        if (! (bool) res.getProperty ("ok", false))
            return res;

        const auto id = res.getProperty ("id", {}).toString();

        if (! stack)
            if (auto err = buildStack (edit, first, sum); err.isNotEmpty())
                return fail (err);

        for (auto& [from, to] : { std::make_pair (feeder, id), std::make_pair (id, sum) })
            if (auto err = connectNodes (edit, from, to); err.isNotEmpty())
                return fail (from + " > " + to + ": " + err);

        auto& module = *findModuleTrack (edit, id);

        if (auto* filter = ensureLayerFilter (module))
            filter->setSettings (settings);

        if (label.isNotEmpty())
            setModuleLabel (module, label);

        auto* params = new juce::DynamicObject();
        params->setProperty ("track", index);
        params->setProperty ("id", id);
        params->setProperty ("plugin", res.getProperty ("name", {}));
        params->setProperty ("format", res.getProperty ("format", {}));
        params->setProperty ("uid", res.getProperty ("uid", {}));
        recordNodeAction (ctx, "process", "addLayer", juce::var (params));

        auto* o = res.getDynamicObject();
        o->setProperty ("track", index);
        o->setProperty ("sum", sum);
        o->setProperty ("layer", settingsVar (module));

        if (label.isNotEmpty())
            o->setProperty ("label", label);

        if (auto now = layerStackOf (edit, trackId))
            o->setProperty ("layers", idList (now->ids()));

        return res;
    }

    // setLayer {plugin, on?, lowKey?, highKey?, lowVelocity?, highVelocity?,
    // transpose?, volumeDb?, pan?}: fine-tuning, booked by executeOp
    juce::var opSetLayer (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        const auto ref = cmd.getProperty ("plugin", {}).toString();
        auto* module = findModuleTrack (edit, ref);

        if (module == nullptr)
            return fail ("no such plugin: " + ref);

        const auto id = moduleIdFor (edit, ref);

        if (findRouteNode (edit, id).cls != "instrument")
            return fail (id + " is not an instrument (setLayer takes the instrument of a layer)");

        if (! LayerSettings::any (cmd))
            return fail ("need on, lowKey, highKey, lowVelocity, highVelocity, transpose, volumeDb or pan");

        // Alone an instrument has the fader of its track
        if ((cmd.hasProperty ("volumeDb") || cmd.hasProperty ("pan")) && ! stackWith (edit, id))
            return fail (id + juce::String::fromUTF8 (" is not a layer — the level of a single instrument is the track fader (trackMix); addLayer {track, name} adds a second one"));

        auto* filter = layerFilterOf (*module);
        auto settings = filter != nullptr ? filter->getSettings() : LayerSettings();

        if (auto err = settings.readFrom (cmd); err.isNotEmpty())
            return fail (err);

        if (filter == nullptr)
            filter = ensureLayerFilter (*module);

        if (filter == nullptr)
            return fail ("insert failed");

        filter->setSettings (settings);
        return resultObj (true, { { "plugin", id }, { "layer", settingsVar (*module) } });
    }

    // removeLayer {plugin}: the instrument with its own effects goes, the
    // others play on
    juce::var opRemoveLayer (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        const auto ref = cmd.getProperty ("plugin", {}).toString();
        auto* module = findModuleTrack (edit, ref);

        if (module == nullptr)
            return fail ("no such plugin: " + ref);

        const auto id = moduleIdFor (edit, ref);
        const auto stack = stackWith (edit, id);

        if (! stack || ! stack->ids().contains (id))
            return fail (id + " is not a layer");

        if (stack->layers.size() < 2)
            return fail (id + juce::String::fromUTF8 (" is the last layer — replace it (pickInstrument) or delete the track (deleteTrack)"));

        auto* p = modulePlugin (*module);
        const auto name = p != nullptr ? p->getName() : module->getName();
        juce::StringArray removed, left;

        for (auto& l : stack->layers)
            if (l.id == id)
                removed = l.modules;
            else
                left.add (l.id);

        for (auto& m : removed)
            removePluginModule (edit, m);

        auto* params = new juce::DynamicObject();
        params->setProperty ("plugin", id);
        params->setProperty ("name", name);
        recordNodeAction (ctx, "process", "removeLayer", juce::var (params));
        return resultObj (true, { { "plugin", id }, { "name", name }, { "removed", idList (removed) },
                                  { "layers", idList (left) }, { "sum", stack->sum } });
    }
}
