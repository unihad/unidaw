#pragma once

#include "Dawd.h"
#include "RotundaDsp.h"

// Rotunda (built-in "Rotunda"): room reverb with three shapes — Near (direct
// echoes, clear stereo), Open (wide and soft) and Swell (the sound rises and
// then falls). Gap with Repeat is an echo in front, Hold freezes the tail.
// The signal path is in RotundaDsp.h; the plugin has no latency.
namespace dawd
{
    class RotundaPlugin : public te::Plugin
    {
    public:
        explicit RotundaPlugin (te::PluginCreationInfo);
        ~RotundaPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Rotunda"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (2, numInputs); }
        double getTailLength() const override;
        BusLayout getBusses() const override                         { return BusLayout::singlePassThrough(); }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override                                 {}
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

        Knob shape, fade, span, wash, smear, grain, dull, gap, repeat, bass, treble, sway, swayRate, hold, blend;

        std::vector<Knob*> knobs()
        {
            return { &shape, &fade, &span, &wash, &smear, &grain, &dull, &gap, &repeat, &bass, &treble, &sway, &swayRate, &hold, &blend };
        }

        rotunda::Processor processor;

        rotunda::Settings settings() const;
    };

    void registerRotundaPlugin (te::Engine&);
}
