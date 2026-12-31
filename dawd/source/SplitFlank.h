#pragma once

#include "Dawd.h"
#include "SplitFlankDsp.h"

// Split Flank (built-in "Split Flank"): a stereo doubler that leaves the low
// end alone. Floor splits the signal; above it the middle gets two copies,
// one a few cents sharp and one as much flat, left and right. Voice picks
// the character (Rough, Close, Open), Spread scales the detune, Reach the
// delays, Input drives the soft limit of the copies, Width pulls them to the
// middle, Output is their level, Blend mixes them with the dry middle. The
// signal path is in SplitFlankDsp.h. The dry signal is not delayed, so there
// is no latency.
namespace dawd
{
    class SplitFlankPlugin : public te::Plugin
    {
    public:
        explicit SplitFlankPlugin (te::PluginCreationInfo);
        ~SplitFlankPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Split Flank"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (2, numInputs); }
        double getTailLength() const override                        { return 0.09; }   // the longest delay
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

        Knob voice, spread, reach, floor, input, width, output, blend;

        std::array<Knob*, 8> knobs() { return { &voice, &spread, &reach, &floor, &input, &width, &output, &blend }; }

        splitflank::Settings current() const;
        splitflank::Processor processor;
    };

    void registerSplitFlankPlugin (te::Engine&);
}
