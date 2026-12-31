#pragma once

#include "Dawd.h"
#include "SkeinDsp.h"

// Skein (built-in "Skein"): a comb with up to four tuned strands. Tune is the
// note, Stack the chord the strands form over it, Regen how long they ring.
// Motion moves them on a wave (Sweep, Through with Gap, Walk with Path) by
// Travel at Rate, a note value, or Speed. The signal path is in SkeinDsp.h;
// the plugin reports its latency.
namespace dawd
{
    class SkeinPlugin : public te::Plugin
    {
    public:
        explicit SkeinPlugin (te::PluginCreationInfo);
        ~SkeinPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Skein"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (2, numInputs); }
        double getLatencySeconds() override;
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

        Knob tune, stack, strands, spread, regen, soften, flip, motion, gap, path, travel, rate, speed, wide, blend;

        std::vector<Knob*> knobs()
        {
            return { &tune, &stack, &strands, &spread, &regen, &soften, &flip, &motion, &gap, &path, &travel, &rate, &speed, &wide, &blend };
        }

        double sampleRate = 44100.0;
        skein::Processor processor;
        int channels = 0;
        std::unique_ptr<te::tempo::Sequence::Position> songPosition;
        double freeCycles = 0.0, freeNext = -1.0;   // Rate Free: cycles so far, song time expected next

        skein::Position positionFor (const te::PluginRenderContext&);
    };

    void registerSkeinPlugin (te::Engine&);
}
