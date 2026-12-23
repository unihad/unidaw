#include "Flank.h"

namespace dawd
{
    const char* FlankPlugin::xmlTypeName = "dawdFlank";

    namespace
    {
        // Order of flank::Voice
        const juce::StringArray voices { "Rough", "Close", "Open" };

        std::function<juce::String (float)> decibels()
        {
            return [] (float v) { return juce::String (v, 1) + " dB"; };
        }

        std::function<juce::String (float)> percent()
        {
            return [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; };
        }
    }

    FlankPlugin::FlankPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto add = [this] (Knob& k, const char* id, const char* name, float start, juce::NormalisableRange<float> range,
                           std::function<juce::String (float)> text, std::function<float (const juce::String&)> value = nullptr) {
            k.value.referTo (state, id, getUndoManager(), start);
            k.param = addParam (id, name, range, text, value);
            k.param->attachToCurrentValue (k.value);
        };

        add (voice, "voice", "Voice", 0.0f, { 0.0f, (float) voices.size() - 1.0f, 1.0f },
             [] (float v) { return voices[juce::jlimit (0, voices.size() - 1, juce::roundToInt (v))]; },
             [] (const juce::String& t) {
                 const int i = voices.indexOf (t.trim(), true);
                 return (float) juce::jmax (0, i >= 0 ? i : t.getIntValue());
             });
        add (spread, "spread", "Spread", 100.0f, { 0.0f, 200.0f }, percent());
        add (input, "input", "Input", 0.0f, { -12.0f, 12.0f }, decibels());
        add (width, "width", "Width", 100.0f, { 0.0f, 100.0f }, percent());
        add (output, "output", "Output", 0.0f, { -24.0f, 12.0f }, decibels());
        add (blend, "blend", "Blend", 50.0f, { 0.0f, 100.0f }, percent());
    }

    FlankPlugin::~FlankPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    flank::Settings FlankPlugin::current() const
    {
        flank::Settings s;
        s.voice = (flank::Voice) juce::jlimit (0, voices.size() - 1, juce::roundToInt (voice.get()));
        s.spread = spread.get() / 100.0;
        s.inputDb = input.get();
        s.width = width.get() / 100.0;
        s.outputDb = output.get();
        s.blend = blend.get() / 100.0;
        return s;
    }

    void FlankPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        processor.setSettings (current());
        processor.prepare (info.sampleRate);
    }

    void FlankPlugin::reset()
    {
        processor.reset();
    }

    void FlankPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        processor.setSettings (current());
        std::array<float*, 2> ptrs {};
        const int n = juce::jmin (fc.destBuffer->getNumChannels(), (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), n, fc.bufferNumSamples);
    }

    void FlankPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerFlankPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<FlankPlugin>();
    }
}
