#pragma once

#include "Dawd.h"
#include "GravelDsp.h"

// Gravel (built-in "Gravel"): lowers sample rate and bit depth. Rate reads
// the input less often, Wander makes that clock uneven, In Filter and Out
// Filter sit before and behind it; Bits sets the number of steps, Coarse,
// Blur, Contour and Zero Step shape them; Drive saturates the result.
// The signal path is in GravelDsp.h; the plugin reports its latency.
namespace dawd
{
    class GravelPlugin : public te::Plugin
    {
    public:
        explicit GravelPlugin (te::PluginCreationInfo);
        ~GravelPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Gravel"; }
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

        struct Knob
        {
            juce::CachedValue<float> value;
            te::AutomatableParameter::Ptr param;
        };

        Knob rate, wander, inFilter, outFilter, bits, coarse, blur, contour, zeroStep, lowCut, drive, blend;

    private:
        double sampleRate = 44100.0;
        gravel::Processor processor;
        int channels = 0;

        std::vector<Knob*> allKnobs();
    };

    void registerGravelPlugin (te::Engine&);
}
