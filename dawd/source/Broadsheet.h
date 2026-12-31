#pragma once

#include "Dawd.h"
#include "BroadsheetDsp.h"

// Broadsheet (built-in "Broadsheet"): plate reverb with five metal sheets
// and a preamp (Stage) in front. Fade is the time to -60 dB up to Endless,
// Gap the time before the reverb, Drift moves its pitch. Bass Cut, Treble
// Cut and two bells shape it, Duck shortens it while the input is loud,
// Spread and Turn place it. The signal path is in BroadsheetDsp.h; the
// plugin has no latency.
namespace dawd
{
    class BroadsheetPlugin : public te::Plugin
    {
    public:
        explicit BroadsheetPlugin (te::PluginCreationInfo);
        ~BroadsheetPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Broadsheet"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (2, numInputs); }
        double getTailLength() const override;
        BusLayout getBusses() const override                         { return BusLayout::singlePassThrough(); }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override                                 {}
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

        Knob sheet, stage, fade, gap, drift, driftRate, bassCut, bassSlope, trebleCut, trebleSlope,
             bell1Gain, bell1Freq, bell1Q, bell2Gain, bell2Freq, bell2Q,
             duckAt, duckFade, duckReturn, spread, turn, push, level, blend;

        std::vector<Knob*> knobs()
        {
            return { &sheet, &stage, &fade, &gap, &drift, &driftRate, &bassCut, &bassSlope, &trebleCut, &trebleSlope,
                     &bell1Gain, &bell1Freq, &bell1Q, &bell2Gain, &bell2Freq, &bell2Q,
                     &duckAt, &duckFade, &duckReturn, &spread, &turn, &push, &level, &blend };
        }

        broadsheet::Processor processor;

        broadsheet::Settings settings() const;
    };

    void registerBroadsheetPlugin (te::Engine&);
}
