#include "SplitFlank.h"

namespace dawd
{
    const char* SplitFlankPlugin::xmlTypeName = "dawdSplitFlank";

    namespace
    {
        // Order of splitflank::Voice
        const juce::StringArray voices { "Rough", "Close", "Open" };

        // Range on a log scale (normalised 0..1 <-> lo..hi)
        juce::NormalisableRange<float> logRange (float lo, float hi)
        {
            return { lo, hi,
                     [] (float a, float b, float v) { return a * std::pow (b / a, v); },
                     [] (float a, float b, float v) { return std::log (v / a) / std::log (b / a); },
                     [] (float a, float b, float v) { return juce::jlimit (a, b, v); } };
        }

        std::function<juce::String (float)> decibels()
        {
            return [] (float v) { return juce::String (v, 1) + " dB"; };
        }

        std::function<juce::String (float)> percent()
        {
            return [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; };
        }
    }

    SplitFlankPlugin::SplitFlankPlugin (te::PluginCreationInfo info) : te::Plugin (info)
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
        add (reach, "reach", "Reach", 100.0f, logRange (50.0f, 200.0f), percent());
        add (floor, "floor", "Floor", 20.0f, logRange (20.0f, 10000.0f), [] (float v) { return juce::String (juce::roundToInt (v)) + " Hz"; });
        add (input, "input", "Input", 0.0f, { -12.0f, 12.0f }, decibels());
        add (width, "width", "Width", 100.0f, { 0.0f, 100.0f }, percent());
        add (output, "output", "Output", 0.0f, { -24.0f, 12.0f }, decibels());
        add (blend, "blend", "Blend", 50.0f, { 0.0f, 100.0f }, percent());
    }

    SplitFlankPlugin::~SplitFlankPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    splitflank::Settings SplitFlankPlugin::current() const
    {
        splitflank::Settings s;
        s.voice = (splitflank::Voice) juce::jlimit (0, voices.size() - 1, juce::roundToInt (voice.get()));
        s.spread = spread.get() / 100.0;
        s.reach = reach.get() / 100.0;
        s.floorHz = floor.get();
        s.inputDb = input.get();
        s.width = width.get() / 100.0;
        s.outputDb = output.get();
        s.blend = blend.get() / 100.0;
        return s;
    }

    void SplitFlankPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        processor.setSettings (current());
        processor.prepare (info.sampleRate);
    }

    void SplitFlankPlugin::reset()
    {
        processor.reset();
    }

    void SplitFlankPlugin::applyToBuffer (const te::PluginRenderContext& fc)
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

    void SplitFlankPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerSplitFlankPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<SplitFlankPlugin>();
    }
}
