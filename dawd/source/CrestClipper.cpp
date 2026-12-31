#include "CrestClipper.h"

namespace dawd
{
    const char* CrestClipperPlugin::xmlTypeName = "dawdCrestClipper";

    CrestClipperPlugin::CrestClipperPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto* um = getUndoManager();
        drive.referTo (state, "drive", um, 0.0f);
        ceiling.referTo (state, "ceiling", um, 0.0f);
        softness.referTo (state, "softness", um, 0.0f);

        auto db = [] (float v) { return juce::String (v, 1) + " dB"; };
        driveParam = addParam ("drive", "Drive", { -12.0f, 24.0f }, db, nullptr);
        ceilingParam = addParam ("ceiling", "Ceiling", { -24.0f, 0.0f }, db, nullptr);
        softnessParam = addParam ("softness", "Softness", { 0.0f, 100.0f },
                                  [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; }, nullptr);

        driveParam->attachToCurrentValue (drive);
        ceilingParam->attachToCurrentValue (ceiling);
        softnessParam->attachToCurrentValue (softness);
    }

    CrestClipperPlugin::~CrestClipperPlugin()
    {
        notifyListenersOfDeletion();

        for (auto& p : allParams())
            p->detachFromCurrentValue();
    }

    std::vector<te::AutomatableParameter::Ptr> CrestClipperPlugin::allParams() const
    {
        return { driveParam, ceilingParam, softnessParam };
    }

    double CrestClipperPlugin::getLatencySeconds()
    {
        return crestclipper::Processor::latencySamples() / sampleRate;
    }

    void CrestClipperPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
    }

    void CrestClipperPlugin::deinitialise() {}

    void CrestClipperPlugin::reset()
    {
        processor.reset();
    }

    void CrestClipperPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        const int chans = fc.destBuffer->getNumChannels();

        if (chans != channels)
        {
            processor.prepare (chans);
            channels = chans;
        }

        std::array<float*, 8> ptrs {};
        const int n = juce::jmin (chans, (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        // Parameters instead of CachedValue: follow the automation
        processor.process (ptrs.data(), n, fc.bufferNumSamples,
                           { driveParam->getCurrentValue(), ceilingParam->getCurrentValue(), softnessParam->getCurrentValue() / 100.0 });
    }

    void CrestClipperPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        te::copyPropertiesToCachedValues (v, drive, ceiling, softness);

        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto& p : allParams())
            p->updateFromAttachedValue();
    }

    void registerCrestClipperPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<CrestClipperPlugin>();
    }
}
