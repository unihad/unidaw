#pragma once

#include "Dawd.h"
#include "GuiseDsp.h"

// Guise (built-in "Guise"): moves the pitch and the throat of one voice.
// Shift moves the pitch in semitones; Throat moves the sound of the voice
// (its formants) up or down; Follow lets the throat move with the pitch, as
// when a tape runs faster. Mode Free shifts by Shift, Snap first moves each
// note to the nearest semitone, Fixed sings every note at C4 plus Shift.
// Grit drives a soft limit with more even overtones, Blend mixes with the
// dry input. Each channel is tracked on its own. The signal path is in
// GuiseDsp.h; the plugin is late by its look-ahead (about 70 ms, the host
// makes up for it).
namespace dawd
{
    class GuisePlugin : public te::Plugin
    {
    public:
        explicit GuisePlugin (te::PluginCreationInfo);
        ~GuisePlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Guise"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (2, numInputs); }
        double getTailLength() const override                        { return 0.05; }
        double getLatencySeconds() override;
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

        Knob shift, throat, grit, blend, mode, follow;

        std::array<Knob*, 6> knobs() { return { &shift, &throat, &grit, &blend, &mode, &follow }; }

        guise::Settings current() const;
        guise::Processor processor;
    };

    void registerGuisePlugin (te::Engine&);
}
