#pragma once

#include "Dawd.h"
#include "HearthDsp.h"

// Hearth (built-in "Hearth"): warm two-stage preamp. Drive is the gain
// into the first stage, Output the gain into the second, harder one (it
// bends earlier on one side: second harmonic first). Low and High are
// shelves of the tone stack between the stages, Source picks the Line or
// the Mic input (a gentle low cut), Blend mixes with the dry signal, Hiss
// adds a quiet noise floor. The signal path itself is in HearthDsp.h; the plugin
// reports its latency.
namespace dawd
{
    class HearthPlugin : public te::Plugin
    {
    public:
        explicit HearthPlugin (te::PluginCreationInfo);
        ~HearthPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Hearth"; }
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

        juce::CachedValue<float> drive, low, high, output, blend, source, hiss;
        te::AutomatableParameter::Ptr driveParam, lowParam, highParam, outputParam, blendParam, sourceParam, hissParam;

    private:
        double sampleRate = 44100.0;
        hearth::Processor processor;
        int channels = 0;

        std::vector<te::AutomatableParameter::Ptr> allParams() const;
    };

    void registerHearthPlugin (te::Engine&);
}
