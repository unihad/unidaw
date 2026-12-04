#pragma once

#include "Routing.h"

#include <functional>

// Sidechain edges: a module listens at its second input (sidechain,
// key) to another signal — e.g. ducking: the compressor on the
// bass follows the kick. The engine can do sidechain only for plugins
// directly on a track (Plugin::sidechainSourceID: send after the chain
// of the source track, return into the plugin's input), not in the rack. The
// module plugin sits in the rack, so a plugin pair of its own on the
// module track carries the key:
//
//   SidechainIn   before the rack — source (sidechainSourceID) onto channels
//                 3/4; the RackInstance takes four channels and passes 3/4 to
//                 the sidechain pins of the plugin (which the wrapper rack already
//                 connected to the plugin)
//   SidechainOut  after the rack — clears channels 3/4 (the dry part
//                 of the rack would otherwise carry the key on)
//
// Without delay (the engine orders the graph); the edge counts for
// the loop check. One key per module.
namespace dawd
{
    class SidechainInPlugin : public te::Plugin
    {
    public:
        explicit SidechainInPlugin (te::PluginCreationInfo);
        ~SidechainInPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Sidechain In"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (4, numInputs); }
        BusLayout getBusses() const override                         { return BusLayout::singleStereoInOut(); }
        bool takesMidiInput() override                               { return true; }
        bool canBeAddedToClip() override                             { return false; }
        bool canBeAddedToRack() override                             { return false; }

        void initialise (const te::PluginInitialisationInfo&) override {}
        void deinitialise() override {}
        void applyToBuffer (const te::PluginRenderContext&) override {}
    };

    class SidechainOutPlugin : public te::Plugin
    {
    public:
        explicit SidechainOutPlugin (te::PluginCreationInfo);
        ~SidechainOutPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Sidechain Out"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (4, numInputs); }
        BusLayout getBusses() const override;
        bool takesMidiInput() override                               { return true; }
        bool canBeAddedToClip() override                             { return false; }
        bool canBeAddedToRack() override                             { return false; }

        void initialise (const te::PluginInitialisationInfo&) override {}
        void deinitialise() override {}
        void applyToBuffer (const te::PluginRenderContext&) override;
    };

    // Register at engine start (before the first load of an edit).
    void registerSidechainPlugins (te::Engine&);

    // Reason why from -> to cannot be a sidechain edge ("" = works).
    // The texts are API contract.
    // reachesFn (a, b): does a reach node b (normal and sidechain
    // edges)? Empty = search itself; routingState passes its cache.
    juce::String sidechainError (te::Edit&, const RouteNode& from, const RouteNode& to,
                                 const std::function<bool (const juce::String&, const juce::String&)>& reachesFn = {});

    // Create/remove an edge — returns: error text or "".
    juce::String connectSidechain (te::Edit&, const juce::String& from, const juce::String& to);
    juce::String disconnectSidechain (te::Edit&, const juce::String& from, const juce::String& to);

    // Source of a module's key ("t0", "p3") or "".
    juce::String sidechainOf (te::Edit&, te::AudioTrack& moduleTrack);

    // Does the module plugin have a sidechain input (pins in the rack)?
    bool hasSidechainInput (te::AudioTrack& moduleTrack);

    // All sidechain edges (from, to), sorted like the feedback edges.
    std::vector<std::pair<juce::String, juce::String>> sidechainEdges (te::Edit&);

    // Targets that id feeds as key — for the loop check.
    juce::StringArray sidechainTargetsOf (te::Edit&, const juce::String& id);

    // Clean up half edges (source gone) — on load.
    void pruneSidechains (te::Edit&);
}
