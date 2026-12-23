#include "Hearth.h"

namespace dawd
{
    const char* HearthPlugin::xmlTypeName = "dawdHearth";

    namespace
    {
        std::function<juce::String (float)> dbText (int decimals)
        {
            return [decimals] (float v) { return juce::String (v, decimals) + " dB"; };
        }

        // Choice parameter: index <-> name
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

    HearthPlugin::HearthPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto* um = getUndoManager();
        drive.referTo (state, "drive", um, 0.0f);
        low.referTo (state, "low", um, 0.0f);
        high.referTo (state, "high", um, 0.0f);
        output.referTo (state, "output", um, 0.0f);
        blend.referTo (state, "blend", um, 100.0f);
        source.referTo (state, "source", um, 0.0f);
        hiss.referTo (state, "hiss", um, 0.0f);

        driveParam = addParam ("drive", "Drive", { -15.0f, 15.0f }, dbText (1), nullptr);
        lowParam = addParam ("low", "Low", { -10.0f, 10.0f }, dbText (1), nullptr);
        highParam = addParam ("high", "High", { -10.0f, 10.0f }, dbText (1), nullptr);
        outputParam = addParam ("output", "Output", { -15.0f, 15.0f }, dbText (1), nullptr);
        blendParam = addParam ("blend", "Blend", { 0.0f, 100.0f }, [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; }, nullptr);
        sourceParam = addParam ("source", "Source", { 0.0f, 1.0f, 1.0f }, choiceText ({ "Line", "Mic" }), choiceValue ({ "Line", "Mic" }));
        hissParam = addParam ("hiss", "Hiss", { 0.0f, 1.0f, 1.0f }, choiceText ({ "Off", "On" }), choiceValue ({ "Off", "On" }));

        driveParam->attachToCurrentValue (drive);
        lowParam->attachToCurrentValue (low);
        highParam->attachToCurrentValue (high);
        outputParam->attachToCurrentValue (output);
        blendParam->attachToCurrentValue (blend);
        sourceParam->attachToCurrentValue (source);
        hissParam->attachToCurrentValue (hiss);
    }

    HearthPlugin::~HearthPlugin()
    {
        notifyListenersOfDeletion();

        for (auto& p : allParams())
            p->detachFromCurrentValue();
    }

    std::vector<te::AutomatableParameter::Ptr> HearthPlugin::allParams() const
    {
        return { driveParam, lowParam, highParam, outputParam, blendParam, sourceParam, hissParam };
    }

    double HearthPlugin::getLatencySeconds()
    {
        return hearth::Processor::latencySamples() / sampleRate;
    }

    void HearthPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
    }

    void HearthPlugin::deinitialise() {}

    void HearthPlugin::reset()
    {
        processor.reset();
    }

    void HearthPlugin::applyToBuffer (const te::PluginRenderContext& fc)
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
        hearth::Settings s;
        s.driveDb = driveParam->getCurrentValue();
        s.lowDb = lowParam->getCurrentValue();
        s.highDb = highParam->getCurrentValue();
        s.outputDb = outputParam->getCurrentValue();
        s.blend = blendParam->getCurrentValue();
        s.mic = sourceParam->getCurrentValue() >= 0.5f;
        s.hiss = hissParam->getCurrentValue() >= 0.5f;
        processor.setSettings (s);

        std::array<float*, 8> ptrs {};
        const int n = juce::jmin (chans, (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), n, fc.bufferNumSamples);
    }

    void HearthPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        te::copyPropertiesToCachedValues (v, drive, low, high, output, blend, source, hiss);

        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto& p : allParams())
            p->updateFromAttachedValue();
    }

    void registerHearthPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<HearthPlugin>();
    }
}
