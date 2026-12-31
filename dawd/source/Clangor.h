#pragma once

#include "Dawd.h"
#include "ClangorDsp.h"

// Clangor (built-in "Clangor"): multiplies the signal with a carrier. Morph
// goes from tremolo-like AM over ring modulation to a frequency shifter,
// Edge hardens the carrier, Regen feeds the output back, Blend mixes the dry
// input in. Source picks the carrier: Tone (Shift, Guard, Turn), Radio
// (Station, Dial, Band, Receiver, Squelch), Follow (the signal itself) and
// Key (the second input) — both with Focus, Body and Hold. The signal path
// is in ClangorDsp.h; the plugin reports its latency.
namespace dawd
{
    class ClangorPlugin : public te::Plugin
    {
    public:
        explicit ClangorPlugin (te::PluginCreationInfo);
        ~ClangorPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Clangor"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmin (2, numInputs); }
        void getChannelNames (juce::StringArray*, juce::StringArray*) override;
        double getLatencySeconds() override;
        BusLayout getBusses() const override                         { return BusLayout::singleStereoInOut(); }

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
            int index() const { return juce::roundToInt (get()); }
        };

        Knob source, morph, edge, regen, blend, shift, guard, turn, station, dial, band, receiver, squelch,
             focus, focusFreq, body, hold;

        std::vector<Knob*> knobs()
        {
            return { &source, &morph, &edge, &regen, &blend, &shift, &guard, &turn, &station, &dial, &band, &receiver, &squelch,
                     &focus, &focusFreq, &body, &hold };
        }

        clangor::Processor processor;
        double sampleRate = 44100.0;
    };

    void registerClangorPlugin (te::Engine&);
}
