#pragma once

#include "Dawd.h"
#include "FlankDsp.h"

// Flank (built-in "Flank"): a stereo doubler. Two copies of the signal, one
// a few cents sharp and one as much flat, a little late and never the same
// amount, stand left and right of the dry input. Voice picks the character
// (Rough, Close, Open), Spread scales the detune, Input drives the soft
// limit of the copies, Width pulls them to the middle, Output is their
// level, Blend mixes them with the dry input. The signal path is in
// FlankDsp.h. The dry input is not delayed, so there is no latency.
namespace dawd
{
    class FlankPlugin : public te::Plugin
    {
    public:
        explicit FlankPlugin (te::PluginCreationInfo);
        ~FlankPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Flank"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (2, numInputs); }
        double getTailLength() const override                        { return 0.06; }   // the longest delay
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

        Knob voice, spread, input, width, output, blend;

        std::array<Knob*, 6> knobs() { return { &voice, &spread, &input, &width, &output, &blend }; }

        flank::Settings current() const;
        flank::Processor processor;
    };

    void registerFlankPlugin (te::Engine&);
}
