#pragma once

#include "Dawd.h"
#include "EmberDsp.h"

// Ember (built-in "Ember"): warm tube-like saturation. Drive (-15..15 dB)
// pushes the signal into a curve that bends earlier on one side (even
// harmonics first), Asymmetry moves its operating point for a stronger
// second harmonic, Hiss adds the quiet noise of an input stage, Blend
// mixes with the dry signal. The signal path is in EmberDsp.h; the plugin
// reports its latency.
namespace dawd
{
    class EmberPlugin : public te::Plugin
    {
    public:
        explicit EmberPlugin (te::PluginCreationInfo);
        ~EmberPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Ember"; }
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

        juce::CachedValue<float> drive, blend, asymmetry, hiss;
        te::AutomatableParameter::Ptr driveParam, blendParam, asymmetryParam, hissParam;

    private:
        double sampleRate = 44100.0;
        ember::Processor processor;
        int channels = 0;

        std::vector<te::AutomatableParameter::Ptr> allParams() const;
    };

    void registerEmberPlugin (te::Engine&);
}
