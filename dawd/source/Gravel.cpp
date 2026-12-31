#include "Gravel.h"

namespace dawd
{
    const char* GravelPlugin::xmlTypeName = "dawdGravel";

    namespace
    {
        // Range on a log scale (normalised 0..1 <-> lo..hi)
        juce::NormalisableRange<float> logRange (float lo, float hi)
        {
            return { lo, hi,
                     [] (float from, float to, float v) { return from * std::pow (to / from, v); },
                     [] (float from, float to, float v) { return std::log (v / from) / std::log (to / from); },
                     [] (float from, float to, float v) { return juce::jlimit (from, to, v); } };
        }

        juce::String hertz (float v)
        {
            return v < 1000.0f ? juce::String (juce::roundToInt (v)) + " Hz" : juce::String (v / 1000.0f, 2) + " kHz";
        }

        // "2.5 kHz", "2.5k", "300 Hz", "300"
        float hertzValue (const juce::String& t)
        {
            return t.getFloatValue() * (t.containsIgnoreCase ("k") ? 1000.0f : 1.0f);
        }

        juce::String percent (float v)
        {
            return juce::String (juce::roundToInt (v)) + " %";
        }
    }

    GravelPlugin::GravelPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto add = [this] (Knob& k, const juce::String& id, const juce::String& name, float start, juce::NormalisableRange<float> range,
                           std::function<juce::String (float)> text, std::function<float (const juce::String&)> value = nullptr) {
            k.value.referTo (state, juce::Identifier (id), getUndoManager(), start);
            k.param = addParam (id, name, range, text, value);
            k.param->attachToCurrentValue (k.value);
        };

        add (rate, "rate", "Rate", 44100.0f, logRange (100.0f, 44100.0f), hertz, hertzValue);
        add (wander, "wander", "Wander", 0.0f, { 0.0f, 100.0f }, percent);
        add (inFilter, "inFilter", "In Filter", 0.0f, { -100.0f, 100.0f }, percent);
        add (outFilter, "outFilter", "Out Filter", 0.0f, { -100.0f, 100.0f }, percent);
        add (bits, "bits", "Bits", 16.0f, { 2.0f, 16.0f, 1.0f }, [] (float v) { return juce::String (juce::roundToInt (v)); });
        add (coarse, "coarse", "Coarse", 0.0f, { 0.0f, 100.0f }, percent);
        add (blur, "blur", "Blur", 0.0f, { 0.0f, 100.0f }, percent);
        add (contour, "contour", "Contour", 0.0f, { 0.0f, 100.0f }, percent);
        add (zeroStep, "zeroStep", "Zero Step", 1.0f, { 0.0f, 1.0f, 1.0f },
             [] (float v) { return juce::String (v < 0.5f ? "Off" : "On"); },
             [] (const juce::String& t) { return t.trim().equalsIgnoreCase ("on") || t.getIntValue() > 0 ? 1.0f : 0.0f; });
        add (lowCut, "lowCut", "Low Cut", 5.0f, logRange (5.0f, 200.0f), hertz, hertzValue);
        add (drive, "drive", "Drive", 0.0f, { 0.0f, 24.0f }, [] (float v) { return juce::String (v, 1) + " dB"; });
        add (blend, "blend", "Blend", 100.0f, { 0.0f, 100.0f }, percent);
    }

    GravelPlugin::~GravelPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : allKnobs())
            k->param->detachFromCurrentValue();
    }

    std::vector<GravelPlugin::Knob*> GravelPlugin::allKnobs()
    {
        return { &rate, &wander, &inFilter, &outFilter, &bits, &coarse, &blur, &contour, &zeroStep, &lowCut, &drive, &blend };
    }

    double GravelPlugin::getLatencySeconds()
    {
        return gravel::Processor::latencySamples() / sampleRate;
    }

    void GravelPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
    }

    void GravelPlugin::deinitialise() {}

    void GravelPlugin::reset()
    {
        processor.reset();
    }

    void GravelPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        const int chans = fc.destBuffer->getNumChannels();

        if (chans != channels)
        {
            processor.prepare (sampleRate, chans);
            channels = chans;
        }

        std::array<float*, 8> ptrs {};
        const int n = juce::jmin (chans, (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        // Parameters instead of CachedValue: follow the automation
        const auto now = [] (const Knob& k) { return (double) k.param->getCurrentValue(); };
        gravel::Settings s;
        s.rate = now (rate);
        s.wander = now (wander) / 100.0;
        s.inFilter = now (inFilter) / 100.0;
        s.outFilter = now (outFilter) / 100.0;
        s.bits = now (bits);
        s.coarse = now (coarse) / 100.0;
        s.blur = now (blur) / 100.0;
        s.contour = now (contour) / 100.0;
        s.zeroStep = now (zeroStep) >= 0.5;
        s.lowCut = now (lowCut);
        s.driveDb = now (drive);
        s.blend = now (blend) / 100.0;
        processor.process (ptrs.data(), n, fc.bufferNumSamples, s);
    }

    void GravelPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        for (auto* k : allKnobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            // The parameter does not read the new value by itself (see Limiter.cpp)
            k->param->updateFromAttachedValue();
        }
    }

    void registerGravelPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<GravelPlugin>();
    }
}
