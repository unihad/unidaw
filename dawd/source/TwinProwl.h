#pragma once

#include "Dawd.h"
#include "TwinProwlDsp.h"

// Twin Prowl (built-in "Twin Prowl"): two moving resonant filters, one
// behind the other or side by side (Routing). Each has Shape, Poles, Cutoff,
// Resonance (peak in dB, up to self-oscillation) and Level; Shift moves both
// cutoffs. One Motion (a wave or random values per note value or Free with
// Speed in Hz, the level of the signal, or its hits) moves both, scaled by
// Depth; how far and which way is set per filter. Color is a soft stage
// behind the first filter, Blend mixes the dry input back. The signal path
// is in TwinProwlDsp.h; the plugin reports its latency.
namespace dawd
{
    class TwinProwlPlugin : public te::Plugin
    {
    public:
        explicit TwinProwlPlugin (te::PluginCreationInfo);
        ~TwinProwlPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Twin Prowl"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (2, numInputs); }
        double getLatencySeconds() override;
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

        // Knobs of one filter
        struct FilterKnobs { Knob shape, poles, cutoff, resonance, level, cutoffMotion, resonanceMotion, levelMotion; };

        std::array<FilterKnobs, 2> filters;
        Knob routing, shift, motion, depth, rate, speed, wave, swing, glide, threshold, sensitivity, attack, decay,
             sustain, release, input, output, color, blend;

        std::vector<Knob*> knobs()
        {
            std::vector<Knob*> all { &routing, &shift, &motion, &depth, &rate, &speed, &wave, &swing, &glide, &threshold, &sensitivity,
                                     &attack, &decay, &sustain, &release, &input, &output, &color, &blend };

            for (auto& f : filters)
                for (auto* k : { &f.shape, &f.poles, &f.cutoff, &f.resonance, &f.level, &f.cutoffMotion, &f.resonanceMotion, &f.levelMotion })
                    all.push_back (k);

            return all;
        }

        double sampleRate = 44100.0;
        twinprowl::Processor processor;
        int channels = 0;
        std::unique_ptr<te::tempo::Sequence::Position> songPosition;
        double freePulses = 0.0, freeNext = -1.0;   // Rate Free: pulses so far, song time expected next

        twinprowl::Position positionFor (const te::PluginRenderContext&);
    };

    void registerTwinProwlPlugin (te::Engine&);
}
