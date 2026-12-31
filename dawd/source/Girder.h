#pragma once

#include "Dawd.h"
#include "GirderDsp.h"

// Girder (built-in "Girder"): bus compressor for groups and the main mix. Grip
// is the ratio, Onset the level where it starts at 4:1 (every ratio has its own
// start next to it), Catch and Recover the way down and back, Lift the gain of
// the compressed path, Level and Direct the faders of the compressed and the
// untouched signal, Paired one reduction for both sides. A key connected as
// sidechain takes over the detector (Sidechain.cpp sets useKey), Key Gain is its
// level there. The signal path itself is in GirderDsp.h.
namespace dawd
{
    class GirderPlugin : public te::Plugin
    {
    public:
        explicit GirderPlugin (te::PluginCreationInfo);
        ~GirderPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Girder"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmin (numInputs, 2); }
        BusLayout getBusses() const override                         { return BusLayout::singleStereoInOut(); }
        void getChannelNames (juce::StringArray*, juce::StringArray*) override;

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override {}
        void reset() override;
        void applyToBuffer (const te::PluginRenderContext&) override;
        void restorePluginStateFromValueTree (const juce::ValueTree&) override;

        juce::CachedValue<bool> useKey;

    private:
        struct Knob
        {
            juce::CachedValue<float> value;
            te::AutomatableParameter::Ptr param;
        };

        Knob onset, grip, catchTime, recover, lift, level, direct, keyGain, paired;
        girder::Processor processor;

        std::array<Knob*, 9> knobs()    { return { &onset, &grip, &catchTime, &recover, &lift, &level, &direct, &keyGain, &paired }; }
        girder::Settings settings() const;
    };

    void registerGirderPlugin (te::Engine&);
}
