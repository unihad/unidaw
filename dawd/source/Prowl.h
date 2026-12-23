#pragma once

#include "Dawd.h"
#include "ProwlDsp.h"

// Prowl (built-in "Prowl"): moving resonant filter. Cutoff, Resonance (peak
// in dB, up to self-oscillation), Shape and Poles set the filter; Motion
// picks what moves it (a wave or random values per note value or Free with
// Speed in Hz, the level of the signal, or its hits) and Depth how far:
// Cutoff, Resonance and Level Motion are the amounts at full Depth. Input
// and Output drive two soft stages (Color Warm or Soft), Blend mixes the dry input
// back. The signal path is in ProwlDsp.h; the plugin reports its latency.
namespace dawd
{
    class ProwlPlugin : public te::Plugin
    {
    public:
        explicit ProwlPlugin (te::PluginCreationInfo);
        ~ProwlPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Prowl"; }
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

        Knob cutoff, resonance, shape, poles, motion, depth, cutoffMotion, resonanceMotion, levelMotion,
             rate, speed, wave, swing, glide, threshold, sensitivity, attack, decay,
             sustain, release, spread, input, output, color, blend;

        std::vector<Knob*> knobs()
        {
            return { &cutoff, &resonance, &shape, &poles, &motion, &depth, &cutoffMotion, &resonanceMotion, &levelMotion,
                     &rate, &speed, &wave, &swing, &glide, &threshold, &sensitivity, &attack, &decay,
                     &sustain, &release, &spread, &input, &output, &color, &blend };
        }

        double sampleRate = 44100.0;
        prowl::Processor processor;
        int channels = 0;
        std::unique_ptr<te::tempo::Sequence::Position> songPosition;
        double freePulses = 0.0, freeNext = -1.0;   // Rate Free: pulses so far, song time expected next

        prowl::Position positionFor (const te::PluginRenderContext&);
    };

    void registerProwlPlugin (te::Engine&);
}
