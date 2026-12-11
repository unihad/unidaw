#include "Saturator.h"

namespace dawd
{
    const char* SaturatorPlugin::xmlTypeName = "dawdSaturator";

    const juce::StringArray& SaturatorPlugin::characterNames()
    {
        static const juce::StringArray names = [] {
            juce::StringArray n;

            for (auto& c : saturator::characters())
                n.add (c.name);

            return n;
        }();
        return names;
    }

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

    SaturatorPlugin::SaturatorPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto* um = getUndoManager();
        heat.referTo (state, "heat", um, 5.0f);
        character.referTo (state, "character", um, 0.0f);
        hot.referTo (state, "hot", um, 0.0f);
        tilt.referTo (state, "tilt", um, 0.0f);
        highpass.referTo (state, "highpass", um, 20.0f);
        bump.referTo (state, "bump", um, 0.0f);
        lowpass.referTo (state, "lowpass", um, 20000.0f);
        steep.referTo (state, "steep", um, 0.0f);
        blend.referTo (state, "blend", um, 100.0f);
        output.referTo (state, "output", um, 0.0f);
        levelMatch.referTo (state, "levelMatch", um, 1.0f);

        const juce::StringArray offOn { "Off", "On" };
        heatParam = addParam ("heat", "Heat", { 0.0f, 10.0f }, [] (float v) { return juce::String (v, 1); }, nullptr);
        characterParam = addParam ("character", "Character", { 0.0f, (float) characterNames().size() - 1, 1.0f },
                                   choiceText (characterNames()), choiceValue (characterNames()));
        hotParam = addParam ("hot", "Hot", { 0.0f, 1.0f, 1.0f }, choiceText (offOn), choiceValue (offOn));
        tiltParam = addParam ("tilt", "Tilt", { -12.0f, 12.0f }, [] (float v) { return juce::String (v, 1) + " dB"; }, nullptr);
        highpassParam = addParam ("highpass", "Highpass", logRange (20.0f, 1000.0f), hz, nullptr);
        bumpParam = addParam ("bump", "Bump", { 0.0f, 1.0f, 1.0f }, choiceText (offOn), choiceValue (offOn));
        lowpassParam = addParam ("lowpass", "Lowpass", logRange (1000.0f, 20000.0f), hz, nullptr);
        steepParam = addParam ("steep", "Lowpass Slope", { 0.0f, 1.0f, 1.0f }, choiceText ({ "Soft", "Steep" }), choiceValue ({ "Soft", "Steep" }));
        blendParam = addParam ("blend", "Blend", { 0.0f, 100.0f }, [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; }, nullptr);
        outputParam = addParam ("output", "Output", { -24.0f, 12.0f }, [] (float v) { return juce::String (v, 1) + " dB"; }, nullptr);
        levelMatchParam = addParam ("levelMatch", "Level Match", { 0.0f, 1.0f, 1.0f }, choiceText (offOn), choiceValue (offOn));

        heatParam->attachToCurrentValue (heat);
        characterParam->attachToCurrentValue (character);
        hotParam->attachToCurrentValue (hot);
        tiltParam->attachToCurrentValue (tilt);
        highpassParam->attachToCurrentValue (highpass);
        bumpParam->attachToCurrentValue (bump);
        lowpassParam->attachToCurrentValue (lowpass);
        steepParam->attachToCurrentValue (steep);
        blendParam->attachToCurrentValue (blend);
        outputParam->attachToCurrentValue (output);
        levelMatchParam->attachToCurrentValue (levelMatch);
    }

    SaturatorPlugin::~SaturatorPlugin()
    {
        notifyListenersOfDeletion();

        for (auto& p : allParams())
            p->detachFromCurrentValue();
    }

    std::vector<te::AutomatableParameter::Ptr> SaturatorPlugin::allParams() const
    {
        return { heatParam, characterParam, hotParam, tiltParam, highpassParam, bumpParam,
                 lowpassParam, steepParam, blendParam, outputParam, levelMatchParam };
    }

    double SaturatorPlugin::getLatencySeconds()
    {
        return saturator::Processor::latencySamples() / sampleRate;
    }

    void SaturatorPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
    }

    void SaturatorPlugin::deinitialise() {}

    void SaturatorPlugin::reset()
    {
        processor.reset();
    }

    void SaturatorPlugin::applyToBuffer (const te::PluginRenderContext& fc)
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
        saturator::Settings s;
        s.drive = heatParam->getCurrentValue();
        s.character = juce::roundToInt (characterParam->getCurrentValue());
        s.hot = hotParam->getCurrentValue() >= 0.5f;
        s.tiltDb = tiltParam->getCurrentValue();
        s.lowCutHz = highpassParam->getCurrentValue();
        s.lowBump = bumpParam->getCurrentValue() >= 0.5f;
        s.highCutHz = lowpassParam->getCurrentValue();
        s.steep = steepParam->getCurrentValue() >= 0.5f;
        s.blend = blendParam->getCurrentValue();
        s.outputDb = outputParam->getCurrentValue();
        s.autoLevel = levelMatchParam->getCurrentValue() >= 0.5f;
        processor.setSettings (s);

        std::array<float*, 8> ptrs {};
        const int n = juce::jmin (chans, (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), n, fc.bufferNumSamples);
    }

    void SaturatorPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        te::copyPropertiesToCachedValues (v, heat, character, hot, tilt, highpass, bump);
        te::copyPropertiesToCachedValues (v, lowpass, steep, blend, output, levelMatch);

        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto& p : allParams())
            p->updateFromAttachedValue();
    }

    void registerSaturatorPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<SaturatorPlugin>();
    }
}
