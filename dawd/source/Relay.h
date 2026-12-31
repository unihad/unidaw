#pragma once

#include "Dawd.h"
#include "RelayDsp.h"

// Relay (built-in "Relay"): early digital delay. Delay is the time at Range 1x
// and Clock 1x; Range makes the memory 2, 4 or 8 times as long and duller,
// Clock runs it up to twice as fast (shorter, brighter, what is in it goes up
// in pitch). Push drives the converter in front of the memory, Repeats feeds
// the delay back, Blend mixes it with the dry signal. The signal path is in
// RelayDsp.h; the plugin reports its latency.
namespace dawd
{
    class RelayPlugin : public te::Plugin
    {
    public:
        explicit RelayPlugin (te::PluginCreationInfo);
        ~RelayPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Relay"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (2, numInputs); }
        double getLatencySeconds() override;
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

        Knob delay, range, clock, push, repeats, blend;

        std::vector<Knob*> knobs() { return { &delay, &range, &clock, &push, &repeats, &blend }; }

        double sampleRate = 44100.0;
        relay::Processor processor;
        int channels = 0;

        relay::Settings settings() const;
    };

    void registerRelayPlugin (te::Engine&);
}
