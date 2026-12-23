#include "Relay.h"

namespace dawd
{
    const char* RelayPlugin::xmlTypeName = "dawdRelay";

    namespace
    {
        const juce::StringArray ranges { "1x", "2x", "4x", "8x" };

        // Number with a fixed count of decimals and a unit
        std::function<juce::String (float)> number (int decimals, juce::String unit)
        {
            return [decimals, unit] (float v) {
                return (decimals > 0 ? juce::String (v, decimals) : juce::String (juce::roundToInt (v))) + unit;
            };
        }
    }

    RelayPlugin::RelayPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto add = [this] (Knob& k, const char* id, const char* name, float start, juce::NormalisableRange<float> span,
                           std::function<juce::String (float)> text, std::function<float (const juce::String&)> value = nullptr) {
            k.value.referTo (state, id, getUndoManager(), start);
            k.param = addParam (id, name, span, text, value);
            k.param->attachToCurrentValue (k.value);
        };

        add (delay, "delay", "Delay", 113.0f, { 0.0f, (float) relay::maxDelayMs }, number (0, " ms"));
        add (range, "range", "Range", 0.0f, { 0.0f, (float) ranges.size() - 1.0f, 1.0f },
             [] (float v) { return ranges[juce::jlimit (0, ranges.size() - 1, juce::roundToInt (v))]; },
             [] (const juce::String& t) { return (float) juce::jmax (0, ranges.indexOf (t.trim(), true)); });
        add (clock, "clock", "Clock", 1.0f, { 1.0f, 2.0f }, number (2, "x"));
        add (push, "push", "Push", 0.0f, { 0.0f, 32.0f }, number (1, " dB"));
        add (repeats, "repeats", "Repeats", 30.0f, { 0.0f, 125.0f }, number (0, " %"));
        add (blend, "blend", "Blend", 35.0f, { 0.0f, 100.0f }, number (0, " %"));
    }

    RelayPlugin::~RelayPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    double RelayPlugin::getLatencySeconds()
    {
        return relay::Processor::latencySamples / sampleRate;
    }

    relay::Settings RelayPlugin::settings() const
    {
        relay::Settings s;
        s.delayMs = delay.get();
        s.range = juce::roundToInt (range.get());
        s.clock = clock.get();
        s.pushDb = push.get();
        s.repeats = repeats.get() / 100.0;
        s.blend = blend.get() / 100.0;
        return s;
    }

    // Until the repeats are 60 dB down, at most 30 s (from 100 % on they never end)
    double RelayPlugin::getTailLength() const
    {
        const auto s = settings();
        const double once = s.delayMs * 0.001 * (1 << s.range) / s.clock + 0.01;
        const double times = s.repeats <= 0.0 ? 1.0 : s.repeats >= 0.99 ? 1.0e6 : 1.0 + std::log (0.001) / std::log (s.repeats);
        return juce::jmin (30.0, once * times);
    }

    void RelayPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
    }

    void RelayPlugin::reset()
    {
        processor.reset();
    }

    void RelayPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        const juce::ScopedNoDenormals noDenormals;
        const int chans = fc.destBuffer->getNumChannels();

        if (chans != channels)
        {
            processor.prepare (sampleRate, chans);
            channels = chans;
        }

        processor.setSettings (settings());

        std::array<float*, 8> ptrs {};
        const int n = juce::jmin (chans, (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), n, fc.bufferNumSamples);
    }

    void RelayPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerRelayPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<RelayPlugin>();
    }
}
