#pragma once

#include "Dawd.h"
#include "ShardDsp.h"

// Shard (built-in "Shard"): an echo made of grains. Each side keeps the
// input in a memory and plays it back in short grains, shifted by Pitch,
// forwards or backwards (Reverse), with Smooth between the grains. Grain and
// Delay run free in ms or on the song grid (Grain Sync, Delay Sync). Spread
// pulls the sides apart in pitch, Grain Skew and Delay Skew in time. Regen feeds the grains back (Routing: Turn, Apart, Bounce) through
// Low Cut and High Cut, so every repeat climbs or falls further. Duck turns
// the grains down while the input plays (or, below 0 dB, only while it
// rests). The signal path is in ShardDsp.h.
namespace dawd
{
    class ShardPlugin : public te::Plugin
    {
    public:
        explicit ShardPlugin (te::PluginCreationInfo);
        ~ShardPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Shard"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (2, numInputs); }
        double getTailLength() const override;
        BusLayout getBusses() const override                         { return BusLayout::singlePassThrough(); }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override;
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

        Knob grain, delay, grainSync, delaySync, pitch, spread, grainSkew, delaySkew, reverse, regen, routing, smooth,
             lowCut, highCut, duck, threshold, attack, release, duckTarget, input, output, blend;

        std::vector<Knob*> knobs()
        {
            return { &grain, &delay, &grainSync, &delaySync, &pitch, &spread, &grainSkew, &delaySkew, &reverse, &regen, &routing,
                     &smooth, &lowCut, &highCut, &duck, &threshold, &attack, &release, &duckTarget, &input, &output, &blend };
        }

        double sampleRate = 44100.0;
        shard::Processor processor;
        bool prepared = false;
        std::unique_ptr<te::tempo::Sequence::Position> songPosition;

        shard::Settings settingsFor (double secondsPerQuarter) const;
    };

    void registerShardPlugin (te::Engine&);
}
