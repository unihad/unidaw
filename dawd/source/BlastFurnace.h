#pragma once

#include "Dawd.h"
#include "FurnaceDsp.h"

// Blast Furnace (built-in "Blast Furnace"): the bigger sibling of Furnace —
// the same heavy compression into distortion (Squash, Grit) with three
// more controls. Tone (500 Hz..20 kHz) is a low pass after the compressor,
// before the distortion: the harmonics stay, the body gets darker.
// Recovery (Slow, Fast) shortens the release and the slow recovery after
// deep gain reduction (less pumping). Blend mixes with the dry signal at
// equal power. The signal path is in FurnaceDsp.h; the plugin reports its
// latency.
namespace dawd
{
    class BlastFurnacePlugin : public te::Plugin
    {
    public:
        explicit BlastFurnacePlugin (te::PluginCreationInfo);
        ~BlastFurnacePlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Blast Furnace"; }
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

        juce::CachedValue<float> squash, grit, tone, recovery, blend;
        te::AutomatableParameter::Ptr squashParam, gritParam, toneParam, recoveryParam, blendParam;

    private:
        double sampleRate = 44100.0;
        furnace::Processor processor;
        int channels = 0;

        std::vector<te::AutomatableParameter::Ptr> allParams() const;
    };

    void registerBlastFurnacePlugin (te::Engine&);
}
