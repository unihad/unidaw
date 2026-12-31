#include "BlastFurnace.h"

namespace dawd
{
    const char* BlastFurnacePlugin::xmlTypeName = "dawdBlastFurnace";

    namespace
    {
        // Frequency range on a log scale (normalised 0..1 <-> lo..hi Hz)
        juce::NormalisableRange<float> logRange (float lo, float hi)
        {
            return { lo, hi,
                     [] (float a, float b, float v) { return a * std::pow (b / a, v); },
                     [] (float a, float b, float v) { return std::log (v / a) / std::log (b / a); },
                     [] (float a, float b, float v) { return juce::jlimit (a, b, v); } };
        }

        juce::String hz (float v)
        {
            return v >= 1000.0f ? juce::String (v / 1000.0f, 2) + " kHz" : juce::String (juce::roundToInt (v)) + " Hz";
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

    BlastFurnacePlugin::BlastFurnacePlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto* um = getUndoManager();
        const furnace::Settings defaults;
        squash.referTo (state, "squash", um, (float) defaults.squash);
        grit.referTo (state, "grit", um, (float) defaults.grit);
        tone.referTo (state, "tone", um, (float) defaults.shadeHz);
        recovery.referTo (state, "recovery", um, 0.0f);
        blend.referTo (state, "blend", um, (float) defaults.blend);

        auto tenth = [] (float v) { return juce::String (v, 1); };
        squashParam = addParam ("squash", "Squash", { 0.0f, 10.0f }, tenth, nullptr);
        gritParam = addParam ("grit", "Grit", { 0.0f, 10.0f }, tenth, nullptr);
        toneParam = addParam ("tone", "Tone", logRange (500.0f, 20000.0f), hz, nullptr);
        recoveryParam = addParam ("recovery", "Recovery", { 0.0f, 1.0f, 1.0f }, choiceText ({ "Slow", "Fast" }), choiceValue ({ "Slow", "Fast" }));
        blendParam = addParam ("blend", "Blend", { 0.0f, 100.0f }, [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; }, nullptr);

        squashParam->attachToCurrentValue (squash);
        gritParam->attachToCurrentValue (grit);
        toneParam->attachToCurrentValue (tone);
        recoveryParam->attachToCurrentValue (recovery);
        blendParam->attachToCurrentValue (blend);
    }

    BlastFurnacePlugin::~BlastFurnacePlugin()
    {
        notifyListenersOfDeletion();

        for (auto& p : allParams())
            p->detachFromCurrentValue();
    }

    std::vector<te::AutomatableParameter::Ptr> BlastFurnacePlugin::allParams() const
    {
        return { squashParam, gritParam, toneParam, recoveryParam, blendParam };
    }

    double BlastFurnacePlugin::getLatencySeconds()
    {
        return furnace::Processor::latencySamples() / sampleRate;
    }

    void BlastFurnacePlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
    }

    void BlastFurnacePlugin::deinitialise() {}

    void BlastFurnacePlugin::reset()
    {
        processor.reset();
    }

    void BlastFurnacePlugin::applyToBuffer (const te::PluginRenderContext& fc)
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
        furnace::Settings s;
        s.squash = squashParam->getCurrentValue();
        s.grit = gritParam->getCurrentValue();
        s.shadeHz = toneParam->getCurrentValue();
        s.fastRecovery = recoveryParam->getCurrentValue() >= 0.5f;
        s.blend = blendParam->getCurrentValue();
        s.equalPowerBlend = true;
        processor.setSettings (s);

        std::array<float*, 8> ptrs {};
        const int n = juce::jmin (chans, (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), n, fc.bufferNumSamples);
    }

    void BlastFurnacePlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        te::copyPropertiesToCachedValues (v, squash, grit, tone, recovery, blend);

        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto& p : allParams())
            p->updateFromAttachedValue();
    }

    void registerBlastFurnacePlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<BlastFurnacePlugin>();
    }
}
