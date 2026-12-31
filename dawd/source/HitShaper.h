#pragma once

#include "Dawd.h"
#include "HitShaperDsp.h"

// Hit Shaper (built-in "Hit Shaper"): transient shaper. Attack makes the
// start of each hit louder or softer, Sustain what rings after it, both
// without a threshold; Attack Length says how long the start lasts. The
// signal path is in HitShaperDsp.h; the plugin reports its lookahead.
namespace dawd
{
    class HitShaperPlugin : public te::Plugin
    {
    public:
        explicit HitShaperPlugin (te::PluginCreationInfo);
        ~HitShaperPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Hit Shaper"; }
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

        juce::CachedValue<float> attack, sustain, attackLength, output;
        te::AutomatableParameter::Ptr attackParam, sustainParam, attackLengthParam, outputParam;

    private:
        double sampleRate = 44100.0;
        hitshaper::Processor processor;
        int channels = 0;

        std::vector<te::AutomatableParameter::Ptr> allParams() const;
    };

    void registerHitShaperPlugin (te::Engine&);
}
