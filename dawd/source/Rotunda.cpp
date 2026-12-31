#include "Rotunda.h"

namespace dawd
{
    const char* RotundaPlugin::xmlTypeName = "dawdRotunda";

    namespace
    {
        // Order of rotunda::Shape
        const juce::StringArray shapeNames { "Near", "Open", "Swell" };
        const juce::StringArray grainNames { "Fine", "Coarse" };
        const juce::StringArray onOff { "Off", "On" };

        // Even steps on a log scale
        juce::NormalisableRange<float> logRange (float from, float to)
        {
            return { from, to,
                     [] (float lo, float hi, float v) { return lo * std::pow (hi / lo, v); },
                     [] (float lo, float hi, float x) { return std::log (x / lo) / std::log (hi / lo); },
                     [] (float lo, float hi, float x) { return juce::jlimit (lo, hi, x); } };
        }

        // Number with a fixed count of decimals and a unit
        std::function<juce::String (float)> number (int decimals, juce::String unit)
        {
            return [decimals, unit] (float v) {
                return (decimals > 0 ? juce::String (v, decimals) : juce::String (juce::roundToInt (v))) + unit;
            };
        }

        juce::String hertz (float v)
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

    RotundaPlugin::RotundaPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto add = [this] (Knob& k, const char* id, const char* name, float start, juce::NormalisableRange<float> range,
                           std::function<juce::String (float)> text, std::function<float (const juce::String&)> value = nullptr) {
            k.value.referTo (state, id, getUndoManager(), start);
            k.param = addParam (id, name, range, text, value);
            k.param->attachToCurrentValue (k.value);
        };
        auto choice = [&add] (Knob& k, const char* id, const char* name, int start, const juce::StringArray& names) {
            add (k, id, name, (float) start, { 0.0f, (float) names.size() - 1.0f, 1.0f }, choiceText (names), choiceValue (names));
        };

        choice (shape, "shape", "Shape", 1, shapeNames);
        add (fade, "fade", "Fade", 2.5f, logRange ((float) rotunda::shortestFade, (float) rotunda::longestFade), number (2, " s"));
        add (span, "span", "Span", 50.0f, { 0.0f, 100.0f }, number (0, " %"));
        add (wash, "wash", "Wash", 100.0f, { 0.0f, 100.0f }, number (0, " %"));
        add (smear, "smear", "Smear", 50.0f, { 0.0f, 100.0f }, number (0, " %"));
        choice (grain, "grain", "Grain", 0, grainNames);
        add (dull, "dull", "Dull", 25.0f, { 0.0f, 100.0f }, number (0, " %"));
        add (gap, "gap", "Gap", 0.0f, { 0.0f, (float) rotunda::longestGapMs, 0.0f, 0.4f }, number (0, " ms"));
        add (repeat, "repeat", "Repeat", 0.0f, { 0.0f, 100.0f }, number (0, " %"));
        add (bass, "bass", "Bass", 0.0f, { -24.0f, 0.0f }, number (1, " dB"));
        add (treble, "treble", "Treble Cut", (float) rotunda::openTreble, logRange (1000.0f, (float) rotunda::openTreble), hertz);
        add (sway, "sway", "Sway", 25.0f, { 0.0f, 100.0f }, number (0, " %"));
        add (swayRate, "swayRate", "Sway Rate", 0.5f, logRange (0.01f, 35.0f), number (2, " Hz"));
        choice (hold, "hold", "Hold", 0, onOff);
        add (blend, "blend", "Blend", 30.0f, { 0.0f, 100.0f }, number (0, " %"));
    }

    RotundaPlugin::~RotundaPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    rotunda::Settings RotundaPlugin::settings() const
    {
        rotunda::Settings s;
        s.shape = (rotunda::Shape) juce::jlimit (0, shapeNames.size() - 1, juce::roundToInt (shape.get()));
        s.fade = fade.get();
        s.span = span.get() / 100.0;
        s.wash = wash.get() / 100.0;
        s.smear = smear.get() / 100.0;
        s.coarse = grain.get() > 0.5f;
        s.dull = dull.get() / 100.0;
        s.gapMs = gap.get();
        s.repeat = repeat.get() / 100.0;
        s.bassDb = bass.get();
        s.trebleHz = treble.get() >= (float) rotunda::openTreble * 0.999f ? rotunda::openTreble : treble.get();
        s.sway = sway.get() / 100.0;
        s.swayHz = swayRate.get();
        s.hold = hold.get() > 0.5f;
        s.blend = blend.get() / 100.0;
        return s;
    }

    // Until the reverb is 60 dB down, at most 30 s (Hold never ends)
    double RotundaPlugin::getTailLength() const
    {
        const double g = 0.001 * gap.get(), r = 0.01 * repeat.get();
        const double echoes = r > 0.0 && g > 0.0 ? g * juce::jmin (200.0, 6.0 / juce::jmax (0.01, -std::log10 (r))) : 0.0;
        const double room = juce::roundToInt (shape.get()) == (int) rotunda::Shape::swell ? 3.0 : 0.5 + fade.get();
        return juce::jmin (30.0, g + echoes + room);
    }

    void RotundaPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        processor.prepare (info.sampleRate);
    }

    void RotundaPlugin::reset()
    {
        processor.reset();
    }

    void RotundaPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        const juce::ScopedNoDenormals noDenormals;
        processor.setSettings (settings());

        std::array<float*, 2> ptrs {};
        const int n = juce::jmin (fc.destBuffer->getNumChannels(), (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), n, fc.bufferNumSamples);
    }

    void RotundaPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerRotundaPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<RotundaPlugin>();
    }
}
