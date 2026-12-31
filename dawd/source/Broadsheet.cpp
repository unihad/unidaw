#include "Broadsheet.h"

namespace dawd
{
    const char* BroadsheetPlugin::xmlTypeName = "dawdBroadsheet";

    namespace
    {
        // Order of broadsheet::tuning().head
        const juce::StringArray sheetNames { "Warm Steel", "Dark Foil", "Bright Steel", "Full Mids", "Smooth Steel" };
        // Order of broadsheet::Stage
        const juce::StringArray stageNames { "Clean", "Transistor", "Valve" };
        const juce::StringArray slopeNames { "6 dB", "12 dB", "24 dB" };
        constexpr std::array<int, 3> slopePoles { 1, 2, 4 };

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

        // A number in front also at the end of the range: the API sets such a knob by number
        juce::String fadeText (float v)
        {
            return juce::String (v, 2) + (v >= (float) broadsheet::longestFade * 0.999f ? " s (endless)" : " s");
        }

        float fadeValue (const juce::String& t)
        {
            return t.trim().equalsIgnoreCase ("Endless") ? (float) broadsheet::longestFade : t.getFloatValue();
        }

        juce::String duckText (float v)   { return v > -0.05f ? "0.0 dB (off)" : juce::String (v, 1) + " dB"; }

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

    BroadsheetPlugin::BroadsheetPlugin (te::PluginCreationInfo info) : te::Plugin (info)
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

        choice (sheet, "sheet", "Sheet", 0, sheetNames);
        choice (stage, "stage", "Stage", 0, stageNames);
        add (fade, "fade", "Fade", 2.5f, logRange ((float) broadsheet::shortestFade, (float) broadsheet::longestFade), fadeText, fadeValue);
        add (gap, "gap", "Gap", 0.0f, { 0.0f, 250.0f }, number (0, " ms"));
        add (drift, "drift", "Drift", 0.0f, { 0.0f, 100.0f }, number (0, " %"));
        add (driftRate, "driftRate", "Drift Rate", 1.0f, logRange (0.2f, 8.0f), number (2, " Hz"));
        add (bassCut, "bassCut", "Bass Cut", 20.0f, logRange (20.0f, 1000.0f), hertz);
        choice (bassSlope, "bassSlope", "Bass Slope", 2, slopeNames);
        add (trebleCut, "trebleCut", "Treble Cut", 20000.0f, logRange (1000.0f, 20000.0f), hertz);
        choice (trebleSlope, "trebleSlope", "Treble Slope", 1, slopeNames);
        add (bell1Gain, "bell1Gain", "Bell 1 Gain", 0.0f, { -24.0f, 24.0f }, number (1, " dB"));
        add (bell1Freq, "bell1Freq", "Bell 1 Freq", 300.0f, logRange (20.0f, 20000.0f), hertz);
        add (bell1Q, "bell1Q", "Bell 1 Q", 0.7f, logRange (0.1f, 10.0f), number (2, ""));
        add (bell2Gain, "bell2Gain", "Bell 2 Gain", 0.0f, { -24.0f, 24.0f }, number (1, " dB"));
        add (bell2Freq, "bell2Freq", "Bell 2 Freq", 2000.0f, logRange (20.0f, 20000.0f), hertz);
        add (bell2Q, "bell2Q", "Bell 2 Q", 0.7f, logRange (0.1f, 10.0f), number (2, ""));
        add (duckAt, "duckAt", "Duck At", 0.0f, { -40.0f, 0.0f }, duckText);
        add (duckFade, "duckFade", "Duck Fade", 0.5f, logRange ((float) broadsheet::shortestFade, 3.5f), number (2, " s"));
        add (duckReturn, "duckReturn", "Duck Return", 125.0f, { 1.0f, 500.0f }, number (0, " ms"));
        add (spread, "spread", "Spread", 100.0f, { 0.0f, 100.0f }, number (0, " %"));
        add (turn, "turn", "Turn", 0.0f, { -45.0f, 45.0f }, number (0, juce::String::fromUTF8 ("\xc2\xb0")));
        add (push, "push", "Push", 0.0f, { -24.0f, 24.0f }, number (1, " dB"));
        add (level, "level", "Level", 0.0f, { -24.0f, 24.0f }, number (1, " dB"));
        add (blend, "blend", "Blend", 30.0f, { 0.0f, 100.0f }, number (0, " %"));
    }

    BroadsheetPlugin::~BroadsheetPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    broadsheet::Settings BroadsheetPlugin::settings() const
    {
        auto poles = [] (const Knob& k) { return slopePoles[(size_t) juce::jlimit (0, 2, juce::roundToInt (k.get()))]; };
        broadsheet::Settings s;
        s.sheet = juce::roundToInt (sheet.get());
        s.stage = (broadsheet::Stage) juce::jlimit (0, stageNames.size() - 1, juce::roundToInt (stage.get()));
        s.fade = broadsheet::fadeKnob (fade.get());
        s.gapMs = gap.get();
        s.drift = drift.get() / 100.0;
        s.driftHz = driftRate.get();
        s.bassCutHz = bassCut.get();
        s.trebleCutHz = trebleCut.get();
        s.bassPoles = poles (bassSlope);
        s.treblePoles = poles (trebleSlope);
        s.bells[0] = { bell1Gain.get(), bell1Freq.get(), bell1Q.get() };
        s.bells[1] = { bell2Gain.get(), bell2Freq.get(), bell2Q.get() };
        s.duckAtDb = duckAt.get() > -0.05f ? 0.0 : duckAt.get();
        s.duckFade = broadsheet::fadeKnob (duckFade.get());
        s.duckReturnMs = duckReturn.get();
        s.spread = spread.get() / 100.0;
        s.turn = turn.get();
        s.pushDb = push.get();
        s.levelDb = level.get();
        s.blend = blend.get() / 100.0;
        return s;
    }

    // Until the reverb is 60 dB down, at most 30 s (Endless never ends)
    double BroadsheetPlugin::getTailLength() const
    {
        return juce::jmin (30.0, 0.001 * gap.get() + 0.3 + fade.get());
    }

    void BroadsheetPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        processor.prepare (info.sampleRate);
    }

    void BroadsheetPlugin::reset()
    {
        processor.reset();
    }

    void BroadsheetPlugin::applyToBuffer (const te::PluginRenderContext& fc)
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

    void BroadsheetPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerBroadsheetPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<BroadsheetPlugin>();
    }
}
