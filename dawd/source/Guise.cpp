#include "Guise.h"

namespace dawd
{
    const char* GuisePlugin::xmlTypeName = "dawdGuise";

    namespace
    {
        // Order of guise::Mode
        const juce::StringArray modes { "Free", "Snap", "Fixed" };
        const juce::StringArray onOff { "Off", "On" };

        std::function<juce::String (float)> semitones()
        {
            return [] (float v) { return (v > 0.0f ? "+" : "") + juce::String (v, 1) + " st"; };
        }

        std::function<juce::String (float)> choice (const juce::StringArray& names)
        {
            return [names] (float v) { return names[juce::jlimit (0, names.size() - 1, juce::roundToInt (v))]; };
        }

        std::function<float (const juce::String&)> choiceValue (const juce::StringArray& names)
        {
            return [names] (const juce::String& t) {
                const int i = names.indexOf (t.trim(), true);
                return (float) juce::jmax (0, i >= 0 ? i : t.getIntValue());
            };
        }
    }

    GuisePlugin::GuisePlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto add = [this] (Knob& k, const char* id, const char* name, float start, juce::NormalisableRange<float> range,
                           std::function<juce::String (float)> text, std::function<float (const juce::String&)> value = nullptr) {
            k.value.referTo (state, id, getUndoManager(), start);
            k.param = addParam (id, name, range, text, value);
            k.param->attachToCurrentValue (k.value);
        };

        add (shift, "shift", "Shift", 0.0f, { -12.0f, 12.0f }, semitones());
        add (throat, "throat", "Throat", 0.0f, { -12.0f, 12.0f }, semitones());
        add (grit, "grit", "Grit", 0.0f, { 0.0f, 10.0f }, [] (float v) { return juce::String (v, 1); });
        add (blend, "blend", "Blend", 100.0f, { 0.0f, 100.0f }, [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; });
        add (mode, "mode", "Mode", 0.0f, { 0.0f, (float) modes.size() - 1.0f, 1.0f }, choice (modes), choiceValue (modes));
        add (follow, "follow", "Follow", 0.0f, { 0.0f, 1.0f, 1.0f }, choice (onOff), choiceValue (onOff));
    }

    GuisePlugin::~GuisePlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    guise::Settings GuisePlugin::current() const
    {
        guise::Settings s;
        s.shift = shift.get();
        s.throat = throat.get();
        s.grit = grit.get();
        s.blend = blend.get() / 100.0;
        s.mode = (guise::Mode) juce::jlimit (0, modes.size() - 1, juce::roundToInt (mode.get()));
        s.follow = follow.get() >= 0.5f;
        return s;
    }

    double GuisePlugin::getLatencySeconds()
    {
        const double rate = sampleRate > 0.0 ? sampleRate : 44100.0;
        return guise::Processor::latencyAt (rate) / rate;
    }

    void GuisePlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        processor.setSettings (current());
        processor.prepare (info.sampleRate);
    }

    void GuisePlugin::reset()
    {
        processor.reset();
    }

    void GuisePlugin::applyToBuffer (const te::PluginRenderContext& fc)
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

    void GuisePlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerGuisePlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<GuisePlugin>();
    }
}
