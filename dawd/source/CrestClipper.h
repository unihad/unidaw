#pragma once

#include "Dawd.h"
#include "CrestClipperDsp.h"

// Crest Clipper (built-in "Crest Clipper"): cuts peaks at a ceiling without
// attack or release. Drive (-12..24 dB) is the gain before it, Ceiling
// (-24..0 dB) the highest sample at the output, Softness (0..100 %) goes from
// a hard edge to a round one. Below the knee the signal passes unchanged.
// The signal path itself is in CrestClipperDsp.h; the plugin reports its latency.
namespace dawd
{
    class CrestClipperPlugin : public te::Plugin
    {
    public:
        explicit CrestClipperPlugin (te::PluginCreationInfo);
        ~CrestClipperPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Crest Clipper"; }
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

        juce::CachedValue<float> drive, ceiling, softness;
        te::AutomatableParameter::Ptr driveParam, ceilingParam, softnessParam;

    private:
        double sampleRate = 44100.0;
        crestclipper::Processor processor;
        int channels = 0;

        std::vector<te::AutomatableParameter::Ptr> allParams() const;
    };

    void registerCrestClipperPlugin (te::Engine&);
}
