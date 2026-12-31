#include "Ember.h"

namespace dawd
{
    const char* EmberPlugin::xmlTypeName = "dawdEmber";

    namespace
    {
        std::function<juce::String (float)> choiceText (juce::StringArray names)
        {
            return [names] (float v) { return names[juce::jlimit (0, names.size() - 1, juce::roundToInt (v))]; };
        }

        std::function<float (const juce::String&)> choiceValue (juce::StringArray names)
        {
            return [names] (const juce::String& t) {
                const int i = names.indexOf (t.trim(), true);
                return (float) juce::jmax (0, i >= 0 ? i : t.getIntValue());
            };
        }
    }

    EmberPlugin::EmberPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto* um = getUndoManager();
        drive.referTo (state, "drive", um, 0.0f);
        blend.referTo (state, "blend", um, 100.0f);
        asymmetry.referTo (state, "asymmetry", um, 0.0f);
        hiss.referTo (state, "hiss", um, 0.0f);

        const juce::StringArray offOn { "Off", "On" };
        driveParam = addParam ("drive", "Drive", { -15.0f, 15.0f }, [] (float v) { return juce::String (v, 1) + " dB"; }, nullptr);
        blendParam = addParam ("blend", "Blend", { 0.0f, 100.0f }, [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; }, nullptr);
        asymmetryParam = addParam ("asymmetry", "Asymmetry", { 0.0f, 1.0f, 1.0f }, choiceText (offOn), choiceValue (offOn));
        hissParam = addParam ("hiss", "Hiss", { 0.0f, 1.0f, 1.0f }, choiceText (offOn), choiceValue (offOn));

        driveParam->attachToCurrentValue (drive);
        blendParam->attachToCurrentValue (blend);
        asymmetryParam->attachToCurrentValue (asymmetry);
        hissParam->attachToCurrentValue (hiss);
    }

    EmberPlugin::~EmberPlugin()
    {
        notifyListenersOfDeletion();

        for (auto& p : allParams())
            p->detachFromCurrentValue();
    }

    std::vector<te::AutomatableParameter::Ptr> EmberPlugin::allParams() const
    {
        return { driveParam, blendParam, asymmetryParam, hissParam };
    }

    double EmberPlugin::getLatencySeconds()
    {
        return ember::Processor::latencySamples() / sampleRate;
    }

    void EmberPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
    }

    void EmberPlugin::deinitialise() {}

    void EmberPlugin::reset()
    {
        processor.reset();
    }

    void EmberPlugin::applyToBuffer (const te::PluginRenderContext& fc)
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
        ember::Settings s;
        s.driveDb = driveParam->getCurrentValue();
        s.blend = blendParam->getCurrentValue();
        s.asymmetry = asymmetryParam->getCurrentValue() >= 0.5f;
        s.hiss = hissParam->getCurrentValue() >= 0.5f;
        processor.setSettings (s);

        std::array<float*, 8> ptrs {};
        const int n = juce::jmin (chans, (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), n, fc.bufferNumSamples);
    }

    void EmberPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        te::copyPropertiesToCachedValues (v, drive, blend, asymmetry, hiss);

        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto& p : allParams())
            p->updateFromAttachedValue();
    }

    void registerEmberPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<EmberPlugin>();
    }
}
