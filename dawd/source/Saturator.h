#pragma once

#include "Dawd.h"
#include "SaturatorDsp.h"

// Saturator (built-in "Saturator"): analog-style distortion with five
// characters. Heat drives the shaper (0..10), Character picks the curve and
// how it follows the level, Hot adds more drive. Tilt (dark .. bright) and
// Highpass (with Bump) act before the shaper, Lowpass (Soft or Steep)
// after it. Level Match keeps the loudness about the same while Heat
// turns; Blend mixes with the dry signal, Output trims the end. The signal
// path itself is in SaturatorDsp.h; the plugin reports its latency.
namespace dawd
{
    class SaturatorPlugin : public te::Plugin
    {
    public:
        explicit SaturatorPlugin (te::PluginCreationInfo);
        ~SaturatorPlugin() override;

        static const char* xmlTypeName;
        static const juce::StringArray& characterNames();

        juce::String getName() const override                        { return "Saturator"; }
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

        juce::CachedValue<float> heat, character, hot, tilt, highpass, bump, lowpass, steep, blend, output, levelMatch;
        te::AutomatableParameter::Ptr heatParam, characterParam, hotParam, tiltParam, highpassParam, bumpParam,
                                      lowpassParam, steepParam, blendParam, outputParam, levelMatchParam;

    private:
        double sampleRate = 44100.0;
        saturator::Processor processor;
        int channels = 0;

        std::vector<te::AutomatableParameter::Ptr> allParams() const;
    };

    void registerSaturatorPlugin (te::Engine&);
}
