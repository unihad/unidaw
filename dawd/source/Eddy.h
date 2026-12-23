#pragma once

#include "Dawd.h"
#include "EddyDsp.h"

// Eddy (built-in "Eddy"): phaser. Center, Chain (number of all-passes),
// Polarity, Double and Notches set the notches; Resonance feeds the signal
// back through a chain of its own (Ring Chain, Ring Polarity, Ring Shift).
// Motion picks what moves it (as in Prowl) and Depth how far: Center,
// Resonance and Ring Motion are the amounts at full Depth. Spread and Sides
// set the right side apart. Input and Output drive two soft stages (Color),
// Blend mixes the dry input back. The signal path is in EddyDsp.h; the
// plugin reports its latency.
namespace dawd
{
    class EddyPlugin : public te::Plugin
    {
    public:
        explicit EddyPlugin (te::PluginCreationInfo);
        ~EddyPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Eddy"; }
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

        Knob center, chain, polarity, doubled, notches, resonance, ringChain, ringPolarity, ringShift,
             motion, depth, centerMotion, resonanceMotion, ringMotion,
             rate, speed, wave, swing, glide, threshold, sensitivity, attack, decay,
             sustain, release, spread, sides, input, output, color, blend;

        std::vector<Knob*> knobs()
        {
            return { &center, &chain, &polarity, &doubled, &notches, &resonance, &ringChain, &ringPolarity, &ringShift,
                     &motion, &depth, &centerMotion, &resonanceMotion, &ringMotion,
                     &rate, &speed, &wave, &swing, &glide, &threshold, &sensitivity, &attack, &decay,
                     &sustain, &release, &spread, &sides, &input, &output, &color, &blend };
        }

        double sampleRate = 44100.0;
        eddy::Processor processor;
        int channels = 0;
        std::unique_ptr<te::tempo::Sequence::Position> songPosition;
        double freePulses = 0.0, freeNext = -1.0;   // Rate Free: pulses so far, song time expected next

        eddy::Position positionFor (const te::PluginRenderContext&);
    };

    void registerEddyPlugin (te::Engine&);
}
