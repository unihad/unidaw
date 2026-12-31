#include "HitShaper.h"

namespace dawd
{
    const char* HitShaperPlugin::xmlTypeName = "dawdHitShaper";

    HitShaperPlugin::HitShaperPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto* um = getUndoManager();
        attack.referTo (state, "attack", um, 0.0f);
        sustain.referTo (state, "sustain", um, 0.0f);
        attackLength.referTo (state, "attackLength", um, 25.0f);
        output.referTo (state, "output", um, 0.0f);

        auto percent = [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; };
        attackParam = addParam ("attack", "Attack", { -100.0f, 100.0f }, percent, nullptr);
        sustainParam = addParam ("sustain", "Sustain", { -100.0f, 100.0f }, percent, nullptr);
        attackLengthParam = addParam ("attackLength", "Attack Length", { 5.0f, 100.0f },
                                      [] (float v) { return juce::String (v, 1) + " ms"; }, nullptr);
        outputParam = addParam ("output", "Output", { -24.0f, 12.0f },
                                [] (float v) { return juce::String (v, 1) + " dB"; }, nullptr);

        attackParam->attachToCurrentValue (attack);
        sustainParam->attachToCurrentValue (sustain);
        attackLengthParam->attachToCurrentValue (attackLength);
        outputParam->attachToCurrentValue (output);
    }

    HitShaperPlugin::~HitShaperPlugin()
    {
        notifyListenersOfDeletion();

        for (auto& p : allParams())
            p->detachFromCurrentValue();
    }

    std::vector<te::AutomatableParameter::Ptr> HitShaperPlugin::allParams() const
    {
        return { attackParam, sustainParam, attackLengthParam, outputParam };
    }

    double HitShaperPlugin::getLatencySeconds()
    {
        return hitshaper::Processor::latencySamples (sampleRate) / sampleRate;
    }

    void HitShaperPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
    }

    void HitShaperPlugin::deinitialise() {}

    void HitShaperPlugin::reset()
    {
        processor.reset();
    }

    void HitShaperPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        std::array<float*, 8> ptrs {};
        const int chans = juce::jmin (fc.destBuffer->getNumChannels(), (int) ptrs.size());

        if (chans != channels)
        {
            processor.prepare (sampleRate, chans);
            channels = chans;
        }

        for (int c = 0; c < chans; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        // Parameters instead of CachedValue: follow the automation
        processor.process (ptrs.data(), chans, fc.bufferNumSamples,
                           { attackParam->getCurrentValue() / 100.0, sustainParam->getCurrentValue() / 100.0,
                             attackLengthParam->getCurrentValue() / 1000.0, outputParam->getCurrentValue() });
    }

    void HitShaperPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        te::copyPropertiesToCachedValues (v, attack, sustain, attackLength, output);

        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto& p : allParams())
            p->updateFromAttachedValue();
    }

    void registerHitShaperPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<HitShaperPlugin>();
    }
}
