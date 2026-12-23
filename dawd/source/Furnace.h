#pragma once

#include "Dawd.h"
#include "FurnaceDsp.h"

// Furnace (built-in "Furnace"): heavy compression and distortion with two
// knobs. Squash (0..10) is the gain into a fast compressor with a high
// ratio: quiet parts come up, at the top it pumps; Grit (0..10) is the gain
// after it into a clipper, from clean to a square wave. Blend mixes with
// the dry signal. The signal path is in FurnaceDsp.h; the plugin reports
// its latency.
namespace dawd
{
    class FurnacePlugin : public te::Plugin
    {
    public:
        explicit FurnacePlugin (te::PluginCreationInfo);
        ~FurnacePlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Furnace"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return numInputs; }
        double getLatencySeconds() override;
        BusLayout getBusses() const override                         { return BusLayout::singlePassThrough(); }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override;
        void reset() override;
        void applyToBuffer (const te::PluginRenderContext&) override;
        void restorePluginStateFromValueTree (const juce::ValueTree&) override;

        juce::CachedValue<float> squash, grit, blend;
        te::AutomatableParameter::Ptr squashParam, gritParam, blendParam;

    private:
        double sampleRate = 44100.0;
        furnace::Processor processor;
        int channels = 0;

        std::vector<te::AutomatableParameter::Ptr> allParams() const;
    };

    void registerFurnacePlugin (te::Engine&);
}
