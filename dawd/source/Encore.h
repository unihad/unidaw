#pragma once

#include "Dawd.h"
#include "EncoreDsp.h"

// Encore (built-in "Encore"): echo in seven machines, from a clean tape to a
// small radio. Sync is a note value locked to the song or Free with Time in
// ms; Slide makes a new time glide there like a tape instead of jumping.
// Machine sets filters, saturation and movement, Layout how the repeats sit
// left and right. Repeats feeds back, Drive saturates, Thin and Dark take lows
// and highs out of every repeat. Push and Level are the gain in front of and
// behind the delay, Blend mixes it with the dry signal, which stays untouched.
// The signal path is in EncoreDsp.h.
namespace dawd
{
    class EncorePlugin : public te::Plugin
    {
    public:
        explicit EncorePlugin (te::PluginCreationInfo);
        ~EncorePlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Encore"; }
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

        Knob sync, time, machine, layout, repeats, drive, thin, dark, slide, push, level, blend;

        std::vector<Knob*> knobs() { return { &sync, &time, &machine, &layout, &repeats, &drive, &thin, &dark, &slide, &push, &level, &blend }; }

        double sampleRate = 44100.0;
        encore::Processor processor;
        int channels = 0;
        std::unique_ptr<te::tempo::Sequence::Position> songPosition;

        encore::Settings settings() const;
        double timeMs (double songSeconds) const;
    };

    void registerEncorePlugin (te::Engine&);
}
