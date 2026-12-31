#include "Furnace.h"

namespace dawd
{
    const char* FurnacePlugin::xmlTypeName = "dawdFurnace";

    FurnacePlugin::FurnacePlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto* um = getUndoManager();
        const furnace::Settings defaults;
        squash.referTo (state, "squash", um, (float) defaults.squash);
        grit.referTo (state, "grit", um, (float) defaults.grit);
        blend.referTo (state, "blend", um, (float) defaults.blend);

        auto tenth = [] (float v) { return juce::String (v, 1); };
        squashParam = addParam ("squash", "Squash", { 0.0f, 10.0f }, tenth, nullptr);
        gritParam = addParam ("grit", "Grit", { 0.0f, 10.0f }, tenth, nullptr);
        blendParam = addParam ("blend", "Blend", { 0.0f, 100.0f }, [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; }, nullptr);

        squashParam->attachToCurrentValue (squash);
        gritParam->attachToCurrentValue (grit);
        blendParam->attachToCurrentValue (blend);
    }

    FurnacePlugin::~FurnacePlugin()
    {
        notifyListenersOfDeletion();

        for (auto& p : allParams())
            p->detachFromCurrentValue();
    }

    std::vector<te::AutomatableParameter::Ptr> FurnacePlugin::allParams() const
    {
        return { squashParam, gritParam, blendParam };
    }

    double FurnacePlugin::getLatencySeconds()
    {
        return furnace::Processor::latencySamples() / sampleRate;
    }

    void FurnacePlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
    }

    void FurnacePlugin::deinitialise() {}

    void FurnacePlugin::reset()
    {
        processor.reset();
    }

    void FurnacePlugin::applyToBuffer (const te::PluginRenderContext& fc)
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
        s.blend = blendParam->getCurrentValue();
        processor.setSettings (s);

        std::array<float*, 8> ptrs {};
        const int n = juce::jmin (chans, (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), n, fc.bufferNumSamples);
    }

    void FurnacePlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        te::copyPropertiesToCachedValues (v, squash, grit, blend);

        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto& p : allParams())
            p->updateFromAttachedValue();
    }

    void registerFurnacePlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<FurnacePlugin>();
    }
}
