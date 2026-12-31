#include "ToneDrive.h"

namespace dawd
{
    const char* ToneDrivePlugin::xmlTypeName = "dawdToneDrive";

    juce::StringArray ToneDrivePlugin::middleFreqNames()
    {
        juce::StringArray n;

        for (auto hz : tonedrive::middleSteps())
            n.add (hz >= 1000.0 ? juce::String (hz / 1000.0, 1) + " kHz" : juce::String (juce::roundToInt (hz)) + " Hz");

        return n;
    }

    namespace
    {
        juce::String db (float v) { return juce::String (v, 1) + " dB"; }
    }

    ToneDrivePlugin::ToneDrivePlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto* um = getUndoManager();
        bass.referTo (state, "bass", um, 0.0f);
        middle.referTo (state, "middle", um, 0.0f);
        middleFreq.referTo (state, "middleFreq", um, 2.0f);
        treble.referTo (state, "treble", um, 0.0f);
        push.referTo (state, "push", um, 0.0f);

        const auto names = middleFreqNames();
        bassParam = addParam ("bass", "Bass", { -15.0f, 15.0f }, db, nullptr);
        middleParam = addParam ("middle", "Middle", { -8.0f, 8.0f }, db, nullptr);
        middleFreqParam = addParam ("middleFreq", "Middle Freq", { 0.0f, (float) names.size() - 1, 1.0f },
                                    [names] (float v) { return names[juce::jlimit (0, names.size() - 1, juce::roundToInt (v))]; },
                                    [names] (const juce::String& t) {
                                        const int i = names.indexOf (t.trim(), true);
                                        return (float) juce::jmax (0, i >= 0 ? i : t.getIntValue());
                                    });
        trebleParam = addParam ("treble", "Treble", { -15.0f, 15.0f }, db, nullptr);
        pushParam = addParam ("push", "Push", { -15.0f, 15.0f }, db, nullptr);

        bassParam->attachToCurrentValue (bass);
        middleParam->attachToCurrentValue (middle);
        middleFreqParam->attachToCurrentValue (middleFreq);
        trebleParam->attachToCurrentValue (treble);
        pushParam->attachToCurrentValue (push);
    }

    ToneDrivePlugin::~ToneDrivePlugin()
    {
        notifyListenersOfDeletion();

        for (auto& p : allParams())
            p->detachFromCurrentValue();
    }

    std::vector<te::AutomatableParameter::Ptr> ToneDrivePlugin::allParams() const
    {
        return { bassParam, middleParam, middleFreqParam, trebleParam, pushParam };
    }

    double ToneDrivePlugin::getLatencySeconds()
    {
        return tonedrive::Processor::latencySamples() / sampleRate;
    }

    void ToneDrivePlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
    }

    void ToneDrivePlugin::deinitialise() {}

    void ToneDrivePlugin::reset()
    {
        processor.reset();
    }

    void ToneDrivePlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        const int chans = fc.destBuffer->getNumChannels();

        if (chans != channels)
        {
            processor.prepare (sampleRate, chans);
            channels = chans;
        }

        // Parameters instead of CachedValue: follow the automation
        tonedrive::Settings s;
        s.bassDb = bassParam->getCurrentValue();
        s.middleDb = middleParam->getCurrentValue();
        s.middleStep = juce::roundToInt (middleFreqParam->getCurrentValue());
        s.trebleDb = trebleParam->getCurrentValue();
        s.pushDb = pushParam->getCurrentValue();
        processor.setSettings (s);

        std::array<float*, 8> ptrs {};
        const int n = juce::jmin (chans, (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), n, fc.bufferNumSamples);
    }

    void ToneDrivePlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        te::copyPropertiesToCachedValues (v, bass, middle, middleFreq, treble, push);

        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto& p : allParams())
            p->updateFromAttachedValue();
    }

    void registerToneDrivePlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<ToneDrivePlugin>();
    }
}
