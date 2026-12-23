#pragma once

#include "Dawd.h"
#include "ToneDriveDsp.h"

// Tone Drive (built-in "Tone Drive"): three-band tone control in front of a
// soft clipper. Bass and Treble are shelves (-15..15 dB), Middle a peak
// (-8..8 dB) at one of six frequencies (Middle Freq), Push drives the
// clipper (-15..15 dB; a positive push comes back partly at the output).
// The bands sit before the clipper, so a boost also drives it. The signal
// path itself is in ToneDriveDsp.h; the plugin reports its latency.
namespace dawd
{
    class ToneDrivePlugin : public te::Plugin
    {
    public:
        explicit ToneDrivePlugin (te::PluginCreationInfo);
        ~ToneDrivePlugin() override;

        static const char* xmlTypeName;
        static juce::StringArray middleFreqNames();

        juce::String getName() const override                        { return "Tone Drive"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return numInputs; }
        double getLatencySeconds() override;
        BusLayout getBusses() const override                         { return BusLayout::singlePassThrough(); }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override;
        void reset() override;
        void applyToBuffer (const te::PluginRenderContext&) override;
        void restorePluginStateFromValueTree (const juce::ValueTree&) override;

        juce::CachedValue<float> bass, middle, middleFreq, treble, push;
        te::AutomatableParameter::Ptr bassParam, middleParam, middleFreqParam, trebleParam, pushParam;

    private:
        double sampleRate = 44100.0;
        tonedrive::Processor processor;
        int channels = 0;

        std::vector<te::AutomatableParameter::Ptr> allParams() const;
    };

    void registerToneDrivePlugin (te::Engine&);
}
