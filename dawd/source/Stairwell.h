#pragma once

#include "Dawd.h"
#include "StairwellDsp.h"

// Stairwell (built-in "Stairwell"): echo whose repeats climb or fall. Step
// moves every partial by the same number of Hz on each pass, so a chord drifts
// apart into bells; a Step below 1 Hz with a Time of a few ms gives an endless
// flanger. Time in ms or, with Sync, a note value; a new time glides there.
// Regen feeds back, from about 67 % the echo sings by itself. Bass Cut and
// Treble Cut act on every pass. Sides: both sides the same or moving apart.
// The signal path is in StairwellDsp.h.
namespace dawd
{
    class StairwellPlugin : public te::Plugin
    {
    public:
        explicit StairwellPlugin (te::PluginCreationInfo);
        ~StairwellPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Stairwell"; }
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

        Knob step, sync, time, regen, bassCut, trebleCut, sides, blend;

        std::vector<Knob*> knobs() { return { &step, &sync, &time, &regen, &bassCut, &trebleCut, &sides, &blend }; }

        double sampleRate = 44100.0;
        stairwell::Processor processor;
        std::unique_ptr<te::tempo::Sequence::Position> songPosition;

        double delaySeconds (double secondsPerQuarter) const;
    };

    void registerStairwellPlugin (te::Engine&);
}
