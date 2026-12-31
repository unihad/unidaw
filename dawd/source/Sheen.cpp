#include "Sheen.h"

namespace dawd
{
    const char* SheenPlugin::xmlTypeName = "dawdSheen";

    namespace
    {
        const juce::StringArray offOn { "Off", "On" };
        const juce::String endless { "endless" };   // Fade at its upper end

        // Range on a log scale (normalised 0..1 <-> lo..hi)
        juce::NormalisableRange<float> logRange (float lo, float hi)
        {
            return { lo, hi,
                     [] (float from, float to, float v) { return from * std::pow (to / from, v); },
                     [] (float from, float to, float v) { return std::log (v / from) / std::log (to / from); },
                     [] (float from, float to, float v) { return juce::jlimit (from, to, v); } };
        }
    }

    SheenPlugin::SheenPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto add = [this] (Knob& k, const char* id, const char* name, float start, juce::NormalisableRange<float> range,
                           std::function<juce::String (float)> text, std::function<float (const juce::String&)> value = nullptr) {
            k.value.referTo (state, id, getUndoManager(), start);
            k.param = addParam (id, name, range, text, value);
            k.param->attachToCurrentValue (k.value);
        };
        constexpr float longest = (float) sheen::longestFade;

        add (fade, "fade", "Fade", 2.0f, logRange ((float) sheen::shortestFade, longest),
             [] (float v) { return juce::String (v, v < 10.0f ? 2 : 1) + " s" + (v >= longest * 0.9999f ? " (" + endless + ")" : juce::String()); },
             [] (const juce::String& t) { return t.containsIgnoreCase (endless) ? longest : t.getFloatValue(); });
        add (bassCut, "bassCut", "Bass Cut", 20.0f, logRange (20.0f, 1000.0f),
             [] (float v) { return juce::String (juce::roundToInt (v)) + " Hz"; });
        add (drift, "drift", "Drift", 0.0f, { 0.0f, 1.0f, 1.0f },
             [] (float v) { return offOn[juce::jlimit (0, 1, juce::roundToInt (v))]; },
             [] (const juce::String& t) {
                 const int i = offOn.indexOf (t.trim(), true);
                 return (float) juce::jlimit (0, 1, i >= 0 ? i : t.getIntValue());
             });
        add (blend, "blend", "Blend", 30.0f, { 0.0f, 100.0f },
             [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; });
    }

    SheenPlugin::~SheenPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    sheen::Settings SheenPlugin::current() const
    {
        sheen::Settings s;
        s.fade = fade.get() >= (float) sheen::longestFade * 0.9999f ? 1.0 : sheen::fadeKnob (fade.get());
        s.bassCutHz = bassCut.get();
        s.drift = juce::roundToInt (drift.get()) == 1;
        s.blend = blend.get() / 100.0;
        return s;
    }

    // Until the reverb is 60 dB down, at most 30 s
    double SheenPlugin::getTailLength() const
    {
        return juce::jmin (30.0, 0.3 + fade.get());
    }

    void SheenPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        processor.setSettings (current());
        processor.prepare (info.sampleRate, 2);
    }

    void SheenPlugin::reset()
    {
        processor.reset();
    }

    void SheenPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        const int channels = juce::jmin (2, fc.destBuffer->getNumChannels());
        std::array<float*, 2> data {};

        for (int c = 0; c < channels; ++c)
            data[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.setSettings (current());
        processor.process (data.data(), channels, fc.bufferNumSamples);
    }

    void SheenPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerSheenPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<SheenPlugin>();
    }
}
