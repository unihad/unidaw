#pragma once

#include "Dawd.h"
#include "SheenDsp.h"

// Sheen (built-in "Sheen"): a plate reverb. Fade sets how long it rings, up
// to Endless; the first tenth of a second stays the same. Bass Cut keeps low
// end out of the plate, Drift lets the tail wander a little in pitch, Blend
// mixes it with the dry signal. Both inputs are summed, the reverb comes back
// in stereo. The signal path is in SheenDsp.h; there is no latency.
namespace dawd
{
    class SheenPlugin : public te::Plugin
    {
    public:
        explicit SheenPlugin (te::PluginCreationInfo);
        ~SheenPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Sheen"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (2, numInputs); }
        double getTailLength() const override;
        BusLayout getBusses() const override                         { return BusLayout::singlePassThrough(); }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override {}
        void reset() override;
        void applyToBuffer (const te::PluginRenderContext&) override;
        void restorePluginStateFromValueTree (const juce::ValueTree&) override;

    private:
        // One knob: value in the state and its parameter
        struct Knob
        {
            juce::CachedValue<float> value;
            te::AutomatableParameter::Ptr param;

            float get() const { return param->getCurrentValue(); }   // follows the automation
        };

        Knob fade, bassCut, drift, blend;

        std::array<Knob*, 4> knobs() { return { &fade, &bassCut, &drift, &blend }; }

        sheen::Settings current() const;
        sheen::Processor processor;
    };

    void registerSheenPlugin (te::Engine&);
}
