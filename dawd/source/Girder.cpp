#include "Girder.h"

namespace dawd
{
    const char* GirderPlugin::xmlTypeName = "dawdGirder";

    namespace
    {
        const juce::StringArray grips    { "1.5:1", "2:1", "3:1", "4:1", "5:1", "10:1" };
        const juce::StringArray catches  { "0.1 ms", "0.3 ms", "1 ms", "3 ms", "10 ms", "30 ms" };
        const juce::StringArray recovers { "0.1 s", "0.2 s", "0.4 s", "0.8 s", "1.6 s", "Auto" };
        const juce::StringArray offOn    { "Off", "On" };

        constexpr float onsetStart = -24.0f;    // dBFS at 4:1 (girder::Tuning::threshold)
        constexpr float faderOff = -48.0f;      // bottom of Level and Direct = off

        juce::String decibels (float v)         { return juce::String (v, 1) + " dB"; }
        double faderGain (float v)              { return v <= faderOff ? 0.0 : juce::Decibels::decibelsToGain ((double) v); }
    }

    GirderPlugin::GirderPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto add = [this] (Knob& k, const char* id, const char* name, float start, juce::NormalisableRange<float> span,
                           std::function<juce::String (float)> text, std::function<float (const juce::String&)> value = nullptr) {
            k.value.referTo (state, id, getUndoManager(), start);
            k.param = addParam (id, name, span, text, value);
            k.param->attachToCurrentValue (k.value);
        };

        auto choice = [&add] (Knob& k, const char* id, const char* name, int start, const juce::StringArray& options) {
            add (k, id, name, (float) start, { 0.0f, (float) options.size() - 1.0f, 1.0f },
                 [&options] (float v) { return options[juce::jlimit (0, options.size() - 1, juce::roundToInt (v))]; },
                 [&options] (const juce::String& t) { return (float) juce::jmax (0, options.indexOf (t.trim(), true)); });
        };

        useKey.referTo (state, "useKey", getUndoManager(), false);
        add (onset, "onset", "Onset", onsetStart, { -44.0f, -4.0f }, decibels);
        choice (grip, "grip", "Grip", 3, grips);
        choice (catchTime, "catch", "Catch", 4, catches);
        choice (recover, "recover", "Recover", 5, recovers);
        add (lift, "lift", "Lift", 0.0f, { -5.0f, 21.0f }, decibels);
        add (level, "level", "Level", 0.0f, { faderOff, 0.0f }, decibels);
        add (direct, "direct", "Direct", faderOff, { faderOff, 0.0f }, decibels);
        add (keyGain, "keyGain", "Key Gain", 0.0f, { -20.0f, 20.0f }, decibels);
        choice (paired, "paired", "Paired", 1, offOn);
    }

    GirderPlugin::~GirderPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    // The two extra inputs are the key (sidechain edge, Sidechain.h)
    void GirderPlugin::getChannelNames (juce::StringArray* ins, juce::StringArray* outs)
    {
        te::Plugin::getChannelNames (ins, outs);

        if (ins != nullptr)
            ins->addArray ({ "Key Left", "Key Right" });
    }

    girder::Settings GirderPlugin::settings() const
    {
        // Parameters instead of CachedValue: follow the automation
        auto now = [] (const Knob& k) { return k.param->getCurrentValue(); };
        girder::Settings s;
        s.onsetDb = now (onset) - onsetStart;
        s.grip = juce::roundToInt (now (grip));
        s.catchTime = juce::roundToInt (now (catchTime));
        s.recover = juce::roundToInt (now (recover));
        s.lift = juce::Decibels::decibelsToGain ((double) now (lift));
        s.level = faderGain (now (level));
        s.direct = faderGain (now (direct));
        s.keyGain = juce::Decibels::decibelsToGain ((double) now (keyGain));
        s.externalKey = useKey.get();
        s.paired = now (paired) >= 0.5f;
        return s;
    }

    void GirderPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        processor.prepare (info.sampleRate);
    }

    void GirderPlugin::reset()
    {
        processor.reset();
    }

    void GirderPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0 || fc.destBuffer->getNumChannels() < 1)
            return;

        const juce::ScopedNoDenormals noDenormals;
        auto& buffer = *fc.destBuffer;
        const int chans = buffer.getNumChannels();
        auto channel = [&] (int c) { return c < chans ? buffer.getWritePointer (c, fc.bufferStartSample) : nullptr; };

        auto* left = channel (0);
        auto* right = channel (1);
        const auto* keyLeft = channel (2);
        const auto* keyRight = channel (3) != nullptr ? channel (3) : keyLeft;

        processor.set (settings());

        for (int i = 0; i < fc.bufferNumSamples; ++i)
            processor.process (left[i], right != nullptr ? right + i : nullptr,
                               keyLeft != nullptr ? keyLeft[i] : 0.0f, keyRight != nullptr ? keyRight[i] : 0.0f);

        te::clearChannels (buffer, 2, -1, fc.bufferStartSample, fc.bufferNumSamples);
    }

    void GirderPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        te::copyPropertiesToCachedValues (v, useKey);

        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerGirderPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<GirderPlugin>();
    }
}
