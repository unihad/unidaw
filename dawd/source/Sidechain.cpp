#include "Sidechain.h"
#include "Girder.h"

#include <algorithm>

namespace dawd
{
    namespace
    {
        const juce::Identifier roleProp ("dawdRole");
        const juce::Identifier moduleProp ("dawdModule");

        juce::String nodeIdOf (te::Edit& edit, te::AudioTrack& t)
        {
            if (t.state.getProperty (roleProp).toString() == "module")
                return "p" + t.state.getProperty (moduleProp).toString();

            if (t.state.getProperty (roleProp).toString() == "group")   // Group bus as key source
                return "g" + t.state.getProperty (moduleProp).toString();

            return trackNodeId (edit, t);
        }

        SidechainInPlugin* sidechainIn (te::AudioTrack& t)
        {
            for (auto* p : t.pluginList.getPlugins())
                if (auto* s = dynamic_cast<SidechainInPlugin*> (p))
                    return s;

            return nullptr;
        }

        SidechainOutPlugin* sidechainOut (te::AudioTrack& t)
        {
            for (auto* p : t.pluginList.getPlugins())
                if (auto* s = dynamic_cast<SidechainOutPlugin*> (p))
                    return s;

            return nullptr;
        }

        te::AudioTrack* sourceTrack (te::Edit& edit, SidechainInPlugin& in)
        {
            return dynamic_cast<te::AudioTrack*> (te::findTrackForID (edit, in.getSidechainSourceID()));
        }

        // Rack pins (1-based) that go to the sidechain pins of the plugin
        // in the wrapper rack — at most two (stereo key)
        juce::Array<int> keyPins (te::AudioTrack& t)
        {
            juce::Array<int> pins;
            auto* rack = moduleRackOf (t);
            auto* plugin = modulePlugin (t);

            if (rack == nullptr || rack->type == nullptr || plugin == nullptr)
                return pins;

            // Main bus: for VST3/LV2 the first input bus, else as many
            // channels as the plugin outputs (Compressor: L, R + trigger)
            juce::StringArray ins, outs;
            plugin->getChannelNames (&ins, &outs);
            int mainIns = outs.size();

            if (auto* ep = dynamic_cast<te::ExternalPlugin*> (plugin))
            {
                auto* pi = ep->getAudioPluginInstance();

                if (pi == nullptr || pi->getBusCount (true) < 2)
                    return pins;

                mainIns = pi->getChannelCountOfBus (true, 0);
            }

            for (auto* c : rack->type->getConnections())
                if (! c->sourceID.get().isValid() && c->destID.get() == plugin->itemID
                    && c->destPin.get() > mainIns && c->sourcePin.get() > 0 && pins.size() < 2)
                    pins.addIfNotAlreadyThere (c->sourcePin.get());

            pins.sort();
            return pins;
        }

        bool reachesWithKeys (te::Edit& edit, const juce::String& from, const juce::String& target)
        {
            juce::StringArray todo { from }, seen;

            while (! todo.isEmpty())
            {
                auto id = todo[todo.size() - 1];
                todo.remove (todo.size() - 1);

                if (id == target)
                    return true;

                if (seen.contains (id))
                    continue;

                seen.add (id);
                auto n = findRouteNode (edit, id);

                if (n.error.isEmpty())
                {
                    todo.addArray (targetsOf (edit, n));
                    todo.addArray (sidechainTargetsOf (edit, id));
                }
            }

            return false;
        }

        // Everything the signal of a node runs through (with the feedback
        // edges); withKeys: also what it only feeds as a key
        juce::StringArray nodesBehind (te::Edit& edit, const juce::String& from, bool withKeys)
        {
            const auto feedback = routingFeedbackEdges (edit);
            juce::StringArray todo { from }, seen;

            while (! todo.isEmpty())
            {
                const auto id = todo[todo.size() - 1];
                todo.remove (todo.size() - 1);

                if (seen.contains (id))
                    continue;

                seen.add (id);

                if (auto n = findRouteNode (edit, id); n.error.isEmpty())
                    todo.addArray (targetsOf (edit, n));

                for (auto& e : feedback)
                    if (e.first == id)
                        todo.add (e.second);

                if (withKeys)
                    todo.addArray (sidechainTargetsOf (edit, id));
            }

            return seen;
        }

        // Node of the track a clip plays on: a lane and frozen audio run into
        // their track
        juce::String nodeOfTrack (te::Edit& edit, te::AudioTrack& t)
        {
            auto* group = laneGroupOf (t);
            return trackNodeId (edit, group != nullptr ? *group : t);
        }

        // Built-in compressors listen to the key only while one is connected
        void listenToKey (te::AudioTrack& t, bool on)
        {
            auto* plugin = modulePlugin (t);

            if (auto* comp = dynamic_cast<te::CompressorPlugin*> (plugin))
                comp->useSidechainTrigger = on;

            if (auto* bus = dynamic_cast<GirderPlugin*> (plugin))
                bus->useKey = on;
        }

        // Rack back to two channels, plugin pair out
        void removeKey (te::AudioTrack& t)
        {
            if (auto* rack = moduleRackOf (t))
            {
                rack->setInputMapping (2, -1);
                rack->setInputMapping (3, -1);
                rack->setNumInputChannels (2);
            }

            if (auto* in = sidechainIn (t))
                in->deleteFromParent();

            if (auto* out = sidechainOut (t))
                out->deleteFromParent();

            listenToKey (t, false);
        }
    }

    //==============================================================================
    const char* SidechainInPlugin::xmlTypeName = "dawdSidechainIn";
    const char* SidechainOutPlugin::xmlTypeName = "dawdSidechainOut";

    SidechainInPlugin::SidechainInPlugin (te::PluginCreationInfo info) : te::Plugin (info) {}
    SidechainInPlugin::~SidechainInPlugin() { notifyListenersOfDeletion(); }

    void SidechainInPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (tape != nullptr && fc.isRendering && fc.destBuffer != nullptr && fc.destBuffer->getNumChannels() >= 4)
            tape->process (*fc.destBuffer, fc.bufferStartSample, fc.bufferNumSamples, fc.editTime.getStart());
    }

    SidechainOutPlugin::SidechainOutPlugin (te::PluginCreationInfo info) : te::Plugin (info) {}
    SidechainOutPlugin::~SidechainOutPlugin() { notifyListenersOfDeletion(); }

    // Four inputs: otherwise the engine appends channels 3/4 unprocessed
    // (passthrough) and the clearing would not arrive
    te::Plugin::BusLayout SidechainOutPlugin::getBusses() const
    {
        return BusLayout::singleInOut (te::ChannelConfiguration::discreteChannels (4),
                                       te::ChannelConfiguration::discreteChannels (4));
    }

    void SidechainOutPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr)
            return;

        for (int c = 2; c < fc.destBuffer->getNumChannels(); ++c)
            fc.destBuffer->clear (c, fc.bufferStartSample, fc.bufferNumSamples);
    }

    //==============================================================================
    // The engine starts about half a second before the range: one second of room
    KeyTape::KeyTape (te::TimePosition renderStart, double rate)
        : file (uniqueTempFile ("dawd-key", ".raw")), sampleRate (rate),
          firstSample (te::toSamples (renderStart, rate) - (juce::int64) rate)
    {
    }

    KeyTape::~KeyTape()
    {
        close();
        file.deleteFile();
    }

    void KeyTape::startWriting()
    {
        close();
        file.deleteFile();
        out = std::make_unique<juce::FileOutputStream> (file);
    }

    void KeyTape::startReading()
    {
        close();
        in = std::make_unique<juce::FileInputStream> (file);
    }

    void KeyTape::close()
    {
        out = nullptr;
        in = nullptr;
    }

    void KeyTape::process (juce::AudioBuffer<float>& buffer, int start, int num, te::TimePosition time)
    {
        constexpr int frame = 2 * (int) sizeof (float);
        const auto pos = (te::toSamples (time, sampleRate) - firstSample) * frame;
        block.assign ((size_t) num * 2, 0.0f);

        if (out != nullptr)
        {
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < num; ++i)
                    block[(size_t) (i * 2 + c)] = buffer.getSample (c + 2, start + i);

            if (pos >= 0 && out->openedOk())
            {
                if (out->getPosition() != pos)
                    out->setPosition (pos);

                out->write (block.data(), (size_t) (num * frame));
            }
        }
        else if (in != nullptr)
        {
            // Outside of what was recorded: silence
            if (pos >= 0 && in->openedOk() && pos < in->getTotalLength())
            {
                in->setPosition (pos);
                in->read (block.data(), num * frame);
            }

            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < num; ++i)
                    buffer.setSample (c + 2, start + i, block[(size_t) (i * 2 + c)]);
        }
    }

    juce::StringArray modulesMissingKey (te::Edit& edit, const juce::Array<te::Clip*>& clips)
    {
        juce::StringArray missing;
        const auto keys = sidechainEdges (edit);

        if (keys.empty() || clips.isEmpty())
            return missing;

        juce::StringArray starts, behind;

        for (auto* c : clips)
            if (auto* t = dynamic_cast<te::AudioTrack*> (c->getTrack()))
                starts.addIfNotAlreadyThere (nodeOfTrack (edit, *t));

        for (auto& id : starts)
            behind.mergeArray (nodesBehind (edit, id, false));

        for (auto& [from, to] : keys)
        {
            auto* t = behind.contains (to) ? findModuleTrack (edit, to) : nullptr;
            auto* rack = t != nullptr ? moduleRackOf (*t) : nullptr;

            if (rack == nullptr || ! rack->isEnabled())
                continue;

            for (auto* c : clipsOfKeys (edit, { to }))
                if (! clips.contains (c))
                {
                    missing.add (to);
                    break;
                }
        }

        return missing;
    }

    juce::Array<te::Clip*> clipsOfKeys (te::Edit& edit, const juce::StringArray& modules)
    {
        juce::StringArray sources;
        juce::Array<te::Clip*> clips;

        for (auto& e : sidechainEdges (edit))
            if (modules.contains (e.second))
                sources.addIfNotAlreadyThere (e.first);

        std::map<juce::String, bool> feeds;   // lanes share the node of their track

        for (auto* t : clipTracks (edit))
        {
            const auto id = nodeOfTrack (edit, *t);
            auto known = feeds.find (id);

            if (known == feeds.end())
            {
                const auto behind = nodesBehind (edit, id, true);
                known = feeds.emplace (id, std::any_of (sources.begin(), sources.end(),
                                                        [&behind] (auto& s) { return behind.contains (s); })).first;
            }

            if (known->second)
                for (auto* c : t->getClips())
                    clips.add (c);
        }

        return clips;
    }

    ScopedKeyTapes::ScopedKeyTapes (te::Edit& edit, const KeyTapes& tapes, const juce::StringArray& modules, bool record)
    {
        for (auto& id : modules)
        {
            auto tape = tapes.find (id);
            auto* t = findModuleTrack (edit, id);
            auto* plugin = t != nullptr ? sidechainIn (*t) : nullptr;

            if (tape == tapes.end() || plugin == nullptr)
                continue;

            if (record)
                tape->second->startWriting();
            else
                tape->second->startReading();

            plugin->tape = tape->second;
            plugins.add (plugin);
        }
    }

    ScopedKeyTapes::~ScopedKeyTapes()
    {
        for (auto& p : plugins)
            if (auto* in = dynamic_cast<SidechainInPlugin*> (p.get()))
                if (auto tape = std::exchange (in->tape, nullptr))
                    tape->close();
    }

    void registerSidechainPlugins (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<SidechainInPlugin>();
        engine.getPluginManager().createBuiltInType<SidechainOutPlugin>();
    }

    //==============================================================================
    juce::String sidechainOf (te::Edit& edit, te::AudioTrack& t)
    {
        if (auto* in = sidechainIn (t))
            if (auto* src = sourceTrack (edit, *in))
                return nodeIdOf (edit, *src);

        return {};
    }

    bool hasSidechainInput (te::AudioTrack& t)
    {
        return ! keyPins (t).isEmpty();
    }

    std::vector<std::pair<juce::String, juce::String>> sidechainEdges (te::Edit& edit)
    {
        return rememberedSidechains (edit, [&edit]
        {
            std::vector<std::pair<juce::String, juce::String>> edges;

            for (auto& id : moduleIds (edit))
                if (auto* t = findModuleTrack (edit, id))
                    if (auto from = sidechainOf (edit, *t); from.isNotEmpty())
                        edges.emplace_back (from, id);

            std::sort (edges.begin(), edges.end());
            return edges;
        });
    }

    juce::StringArray sidechainTargetsOf (te::Edit& edit, const juce::String& id)
    {
        juce::StringArray targets;

        for (auto& e : sidechainEdges (edit))
            if (e.first == id)
                targets.add (e.second);

        return targets;
    }

    juce::String sidechainError (te::Edit& edit, const RouteNode& from, const RouteNode& to,
                                 const std::function<bool (const juce::String&, const juce::String&)>& reachesFn)
    {
        if (from.error.isNotEmpty())
            return from.error;

        if (to.error.isNotEmpty())
            return to.error;

        if (from.kind == "main")
            return "main has no output";

        if (to.kind != "plugin")
            return "sidechain goes into a plugin";

        if (from.out != "audio" || to.in != "audio")
            return "sidechain is audio only";

        if (! hasSidechainInput (*to.track))
            return "plugin has no sidechain input";

        if (auto cur = sidechainOf (edit, *to.track); cur.isNotEmpty())
            return cur == from.id ? "already connected" : "sidechain already taken by " + cur;

        if (from.id == to.id || (reachesFn ? reachesFn (to.id, from.id) : reachesWithKeys (edit, to.id, from.id)))
            return "would create a loop";

        return {};
    }

    juce::String connectSidechain (te::Edit& edit, const juce::String& fromId, const juce::String& toId)
    {
        auto from = findRouteNode (edit, fromId);
        auto to = findRouteNode (edit, toId);

        if (auto err = sidechainError (edit, from, to); err.isNotEmpty())
            return err;

        auto& t = *to.track;
        auto* rack = moduleRackOf (t);
        auto pins = keyPins (t);

        // Leftovers of an edge whose source is gone
        removeKey (t);

        juce::ValueTree inState (te::IDs::PLUGIN);
        inState.setProperty (te::IDs::type, SidechainInPlugin::xmlTypeName, nullptr);

        juce::ValueTree outState (te::IDs::PLUGIN);
        outState.setProperty (te::IDs::type, SidechainOutPlugin::xmlTypeName, nullptr);

        // In directly before the rack (after AuxReturn and feedback return),
        // Out directly after it
        auto rackIndex = t.pluginList.indexOf (rack);
        auto inPlugin = t.pluginList.insertPlugin (inState, rackIndex);
        t.pluginList.insertPlugin (outState, rackIndex + 2);

        if (inPlugin == nullptr)
            return "sidechain failed";

        // Channels 1/2 stay the signal of the module, 3/4 are the key
        inPlugin->setSidechainSourceID (from.track->itemID);

        for (int c = 0; c < 4; ++c)
            inPlugin->makeConnection (c, c, nullptr);

        rack->setNumInputChannels (4);
        rack->setInputMapping (2, pins[0]);
        rack->setInputMapping (3, pins.size() > 1 ? pins[1] : -1);

        listenToKey (t, true);

        return {};
    }

    juce::String disconnectSidechain (te::Edit& edit, const juce::String& fromId, const juce::String& toId)
    {
        auto from = findRouteNode (edit, fromId);
        auto to = findRouteNode (edit, toId);

        if (from.error.isNotEmpty())
            return from.error;

        if (to.error.isNotEmpty())
            return to.error;

        if (to.kind != "plugin" || sidechainOf (edit, *to.track) != from.id)
            return "not connected";

        removeKey (*to.track);
        return {};
    }

    void pruneSidechains (te::Edit& edit)
    {
        for (auto& id : moduleIds (edit))
            if (auto* t = findModuleTrack (edit, id))
                if (sidechainIn (*t) != nullptr && sidechainOf (edit, *t).isEmpty())
                    removeKey (*t);
    }
}
