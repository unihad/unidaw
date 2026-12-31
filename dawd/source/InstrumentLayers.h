#pragma once

#include "Dawd.h"

#include <array>
#include <atomic>

// Instrument layers: one MIDI track plays several instruments as one. Each
// layer is a normal instrument module of the matrix, all of them run into
// one module with the Layer Sum plugin; the chain of the track goes on
// behind it, with one fader (Routing.h, LayerStack):
//
//   t0 -> p1 (4OSC)  -> p3 (Layer Sum) -> effects -> main
//      -> p2 (Surge) ->
//
// The filter of a layer (keys, velocities, transpose, on) is the Layer
// Filter plugin on the module track before the rack of the instrument.
namespace dawd
{
    // What a layer plays, and how loud it goes into the sum
    struct LayerSettings
    {
        bool on = true;
        int lowKey = 0, highKey = 127;            // as played, before transpose
        int lowVelocity = 1, highVelocity = 127;
        int transpose = 0;                        // semitones
        double volumeDb = 0.0, pan = 0.0;         // behind the layer, into the sum

        // Take over the fields of a command; "" or the error (nothing changed)
        juce::String readFrom (const juce::var&);
        void writeTo (juce::DynamicObject&) const;
        static bool any (const juce::var&);       // does the command name a field?
    };

    class LayerFilterPlugin : public te::Plugin
    {
    public:
        explicit LayerFilterPlugin (te::PluginCreationInfo);
        ~LayerFilterPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Layer Filter"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return numInputs; }
        BusLayout getBusses() const override                         { return BusLayout::singlePassThrough(); }
        bool takesMidiInput() override                               { return true; }
        bool canBeAddedToClip() override                             { return false; }
        bool canBeAddedToRack() override                             { return false; }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override {}
        void reset() override;
        void applyToBuffer (const te::PluginRenderContext&) override;
        void restorePluginStateFromValueTree (const juce::ValueTree&) override;

        LayerSettings getSettings() const;
        void setSettings (const LayerSettings&);

    private:
        std::atomic<bool> on { true };
        std::atomic<int> lowKey { 0 }, highKey { 127 }, lowVelocity { 1 }, highVelocity { 127 }, transpose { 0 };

        // Sounding notes, audio thread only: played key -> key sent on + 1.
        // A note-off follows its note-on, also after the filter changed
        std::array<std::array<juce::uint8, 128>, 16> held {};

        void load();
    };

    // The sum of the layers: passes the audio on; the module is the place of
    // the track fader and the clip levels
    class LayerSumPlugin : public te::Plugin
    {
    public:
        explicit LayerSumPlugin (te::PluginCreationInfo);
        ~LayerSumPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Layer Sum"; }
        BusLayout getBusses() const override                         { return BusLayout::singleStereoInOut(); }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return numInputs; }
        bool takesMidiInput() override                               { return true; }

        void initialise (const te::PluginInitialisationInfo&) override {}
        void deinitialise() override {}
        void applyToBuffer (const te::PluginRenderContext&) override {}
    };

    void registerLayerPlugins (te::Engine&);

    // Filter of an instrument module, nullptr without; ensure puts a neutral
    // one before its rack
    LayerFilterPlugin* layerFilterOf (te::AudioTrack& moduleTrack);
    LayerFilterPlugin* ensureLayerFilter (te::AudioTrack& moduleTrack);

    // Level and pan of the layers onto the last module of each layer (an
    // effect behind the instrument of one layer moves the place). After every
    // change of the edit and on load.
    void syncLayers (te::Edit&);
}
