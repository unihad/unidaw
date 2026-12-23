#pragma once

#include "Dawd.h"
#include "OxbowDsp.h"

// Oxbow (built-in "Oxbow"): two delays, A and B, with the sound of an early
// digital delay. Time sets how much memory is in use; Clock and Stretch set
// how fast it runs, so they change length, pitch and treble together.
// Routing connects the two (Shared, Split, Diffuse, Chain, Crossed, Bounce),
// Wobble moves the clock, Hold loops what is in the memory, High Cut and Low
// Cut sit in the feedback. The signal path is in OxbowDsp.h; the plugin
// reports its latency.
namespace dawd
{
    class OxbowPlugin : public te::Plugin
    {
    public:
        explicit OxbowPlugin (te::PluginCreationInfo);
        ~OxbowPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Oxbow"; }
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

        struct LineKnobs { Knob time, sync, regen, level, pan, flip, wobble; };

        LineKnobs a, b;
        Knob stretch, clock, drive, routing, hold, wobble, rate, speed, wave, highCut, lowCut, filter, blend;

        std::vector<Knob*> knobs()
        {
            return { &a.time, &a.sync, &b.time, &b.sync, &stretch, &clock, &drive, &routing, &a.regen, &b.regen, &hold,
                     &a.level, &b.level, &a.pan, &b.pan, &a.flip, &b.flip,
                     &wobble, &rate, &speed, &wave, &a.wobble, &b.wobble, &highCut, &lowCut, &filter, &blend };
        }

        double sampleRate = 44100.0;
        oxbow::Processor processor;
        int channels = 0;
        std::unique_ptr<te::tempo::Sequence::Position> songPosition;
        double freeTurns = 0.0, freeNext = -1.0;   // Wobble Rate Free: turns so far, song time expected next

        struct Turns { double at = 0.0, perSecond = 0.0; };
        Turns turnsFor (const te::PluginRenderContext&);
        oxbow::Line lineFor (const LineKnobs&, double secondsPerQuarter) const;
    };

    void registerOxbowPlugin (te::Engine&);
}
