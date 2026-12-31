#include "InstrumentLayers.h"
#include "Routing.h"

namespace dawd
{
    namespace
    {
        const juce::Identifier onProp ("layerOn"), lowKeyProp ("layerLowKey"), highKeyProp ("layerHighKey"),
                               lowVelProp ("layerLowVelocity"), highVelProp ("layerHighVelocity"),
                               transposeProp ("layerTranspose"), volumeProp ("layerVolumeDb"), panProp ("layerPan");

        bool isNumber (const juce::var& v)  { return v.isInt() || v.isInt64() || v.isDouble(); }

        juce::String readInt (const juce::var& cmd, const char* key, int lo, int hi, int& out)
        {
            if (! cmd.hasProperty (key))
                return {};

            const auto v = cmd.getProperty (key, {});

            if (! isNumber (v) || (double) v != std::floor ((double) v) || (double) v < lo || (double) v > hi)
                return juce::String (key) + " must be a whole number from " + juce::String (lo) + " to " + juce::String (hi);

            out = (int) (double) v;
            return {};
        }

        juce::String readDouble (const juce::var& cmd, const char* key, double lo, double hi, double& out)
        {
            if (! cmd.hasProperty (key))
                return {};

            const auto v = cmd.getProperty (key, {});

            if (! isNumber (v) || ! ((double) v >= lo && (double) v <= hi))
                return juce::String (key) + " must be a number from " + juce::String (lo) + " to " + juce::String (hi);

            out = (double) v;
            return {};
        }
    }

    //==============================================================================
    bool LayerSettings::any (const juce::var& cmd)
    {
        for (auto key : { "on", "lowKey", "highKey", "lowVelocity", "highVelocity", "transpose", "volumeDb", "pan" })
            if (cmd.hasProperty (key))
                return true;

        return false;
    }

    juce::String LayerSettings::readFrom (const juce::var& cmd)
    {
        auto s = *this;

        if (cmd.hasProperty ("on"))
        {
            const auto v = cmd.getProperty ("on", {});

            if (! v.isBool() && ! isNumber (v))
                return "on must be true or false";

            s.on = (bool) v;
        }

        for (auto err : { readInt (cmd, "lowKey", 0, 127, s.lowKey), readInt (cmd, "highKey", 0, 127, s.highKey),
                          readInt (cmd, "lowVelocity", 1, 127, s.lowVelocity), readInt (cmd, "highVelocity", 1, 127, s.highVelocity),
                          readInt (cmd, "transpose", -48, 48, s.transpose),
                          readDouble (cmd, "volumeDb", -100.0, 6.0, s.volumeDb), readDouble (cmd, "pan", -1.0, 1.0, s.pan) })
            if (err.isNotEmpty())
                return err;

        if (s.lowKey > s.highKey)
            return "lowKey (" + juce::String (s.lowKey) + ") is above highKey (" + juce::String (s.highKey) + ")";

        if (s.lowVelocity > s.highVelocity)
            return "lowVelocity (" + juce::String (s.lowVelocity) + ") is above highVelocity (" + juce::String (s.highVelocity) + ")";

        *this = s;
        return {};
    }

    void LayerSettings::writeTo (juce::DynamicObject& o) const
    {
        o.setProperty ("on", on);
        o.setProperty ("lowKey", lowKey);
        o.setProperty ("highKey", highKey);
        o.setProperty ("lowVelocity", lowVelocity);
        o.setProperty ("highVelocity", highVelocity);
        o.setProperty ("transpose", transpose);
        o.setProperty ("volumeDb", volumeDb);
        o.setProperty ("pan", pan);
    }

    //==============================================================================
    const char* LayerFilterPlugin::xmlTypeName = "dawdLayerFilter";
    const char* LayerSumPlugin::xmlTypeName = "dawdLayerSum";

    LayerFilterPlugin::LayerFilterPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        load();
    }

    LayerFilterPlugin::~LayerFilterPlugin()
    {
        notifyListenersOfDeletion();
    }

    LayerSettings LayerFilterPlugin::getSettings() const
    {
        LayerSettings s;
        s.on = state.getProperty (onProp, true);
        s.lowKey = state.getProperty (lowKeyProp, 0);
        s.highKey = state.getProperty (highKeyProp, 127);
        s.lowVelocity = state.getProperty (lowVelProp, 1);
        s.highVelocity = state.getProperty (highVelProp, 127);
        s.transpose = state.getProperty (transposeProp, 0);
        s.volumeDb = state.getProperty (volumeProp, 0.0);
        s.pan = state.getProperty (panProp, 0.0);
        return s;
    }

    void LayerFilterPlugin::setSettings (const LayerSettings& s)
    {
        state.setProperty (onProp, s.on, nullptr);
        state.setProperty (lowKeyProp, s.lowKey, nullptr);
        state.setProperty (highKeyProp, s.highKey, nullptr);
        state.setProperty (lowVelProp, s.lowVelocity, nullptr);
        state.setProperty (highVelProp, s.highVelocity, nullptr);
        state.setProperty (transposeProp, s.transpose, nullptr);
        state.setProperty (volumeProp, s.volumeDb, nullptr);
        state.setProperty (panProp, s.pan, nullptr);
        load();
    }

    void LayerFilterPlugin::load()
    {
        const auto s = getSettings();
        on = s.on;
        lowKey = s.lowKey;
        highKey = s.highKey;
        lowVelocity = s.lowVelocity;
        highVelocity = s.highVelocity;
        transpose = s.transpose;
    }

    void LayerFilterPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        for (auto& p : { onProp, lowKeyProp, highKeyProp, lowVelProp, highVelProp, transposeProp, volumeProp, panProp })
            if (v.hasProperty (p))
                state.setProperty (p, v.getProperty (p), nullptr);
            else
                state.removeProperty (p, nullptr);

        load();
    }

    void LayerFilterPlugin::initialise (const te::PluginInitialisationInfo&)
    {
        reset();
    }

    void LayerFilterPlugin::reset()
    {
        for (auto& channel : held)
            channel.fill (0);
    }

    void LayerFilterPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        // Only notes reach an instrument. The audio of a frozen track goes
        // straight into the sum (Freeze.cpp), here it would sound once per layer
        if (fc.destBuffer != nullptr)
            fc.destBuffer->clear (fc.bufferStartSample, fc.bufferNumSamples);

        if (fc.bufferForMidiMessages == nullptr)
            return;

        auto& midi = *fc.bufferForMidiMessages;

        if (midi.isAllNotesOff)
            reset();

        const bool plays = on;
        const int keyLo = lowKey, keyHi = highKey, velLo = lowVelocity, velHi = highVelocity, shift = transpose;

        midi.removeIf ([&] (te::MidiMessageWithSource& m)
        {
            const bool noteOn = m.isNoteOn();

            if (! noteOn && ! m.isNoteOff() && ! m.isAftertouch())
                return false;   // controllers, bend, pressure reach every layer

            auto& to = held[(size_t) juce::jlimit (0, 15, m.getChannel() - 1)][(size_t) (m.getNoteNumber() & 127)];

            if (noteOn)
            {
                const int key = m.getNoteNumber(), vel = m.getVelocity(), out = key + shift;

                if (! plays || key < keyLo || key > keyHi || vel < velLo || vel > velHi || out < 0 || out > 127)
                    return true;

                to = (juce::uint8) (out + 1);
            }

            if (to == 0)
                return true;    // its note-on did not pass

            const int out = to - 1;

            if (m.isNoteOff())
                to = 0;

            m.setNoteNumber (out);
            return false;
        });
    }

    //==============================================================================
    LayerSumPlugin::LayerSumPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
    }

    LayerSumPlugin::~LayerSumPlugin()
    {
        notifyListenersOfDeletion();
    }

    void registerLayerPlugins (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<LayerFilterPlugin>();
        engine.getPluginManager().createBuiltInType<LayerSumPlugin>();
    }

    //==============================================================================
    LayerFilterPlugin* layerFilterOf (te::AudioTrack& t)
    {
        for (auto* p : t.pluginList.getPlugins())
            if (auto* f = dynamic_cast<LayerFilterPlugin*> (p))
                return f;

        return nullptr;
    }

    LayerFilterPlugin* ensureLayerFilter (te::AudioTrack& t)
    {
        if (auto* f = layerFilterOf (t))
            return f;

        juce::ValueTree st (te::IDs::PLUGIN);
        st.setProperty (te::IDs::type, LayerFilterPlugin::xmlTypeName, nullptr);

        // Directly before the instrument
        const auto at = t.pluginList.indexOf (moduleRackOf (t));
        return dynamic_cast<LayerFilterPlugin*> (t.pluginList.insertPlugin (st, juce::jmax (1, at)).get());
    }

    void syncLayers (te::Edit& edit)
    {
        for (auto& stack : layerStacks (edit))
            for (auto& layer : stack.layers)
            {
                auto* inst = findModuleTrack (edit, layer.id);
                auto* filter = inst != nullptr ? layerFilterOf (*inst) : nullptr;
                const auto s = filter != nullptr ? filter->getSettings() : LayerSettings();

                for (auto& id : layer.modules)
                    if (auto* m = findModuleTrack (edit, id))
                        if (auto* vol = m->getVolumePlugin())
                        {
                            const bool last = id == layer.modules[layer.modules.size() - 1];
                            const auto db = last ? (float) s.volumeDb : 0.0f, pan = last ? (float) s.pan : 0.0f;

                            if (std::abs (vol->getVolumeDb() - db) > 0.001f)
                                vol->setVolumeDb (db);

                            if (std::abs (vol->getPan() - pan) > 0.0001f)
                                vol->setPan (pan);
                        }
            }
    }
}
