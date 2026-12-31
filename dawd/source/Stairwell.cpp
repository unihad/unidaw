#include "Stairwell.h"

namespace dawd
{
    const char* StairwellPlugin::xmlTypeName = "dawdStairwell";

    namespace
    {
        struct NoteChoice { const char* name; double quarters; };

        // D = dotted, T = triplet; 0 = Free (Time in ms)
        constexpr std::array<NoteChoice, 21> notes { {
            { "Free", 0.0 }, { "1/64", 0.0625 }, { "1/32T", 1.0 / 12.0 }, { "1/32", 0.125 }, { "1/16T", 1.0 / 6.0 }, { "1/32D", 0.1875 },
            { "1/16", 0.25 }, { "1/8T", 1.0 / 3.0 }, { "1/16D", 0.375 }, { "1/8", 0.5 }, { "1/4T", 2.0 / 3.0 }, { "1/8D", 0.75 },
            { "1/4", 1.0 }, { "1/2T", 4.0 / 3.0 }, { "1/4D", 1.5 }, { "1/2", 2.0 }, { "1/1T", 8.0 / 3.0 }, { "1/2D", 3.0 },
            { "1/1", 4.0 }, { "1/1D", 6.0 }, { "2/1", 8.0 } } };

        const juce::StringArray sideNames { "Same", "Opposite" };

        juce::StringArray noteNames()
        {
            juce::StringArray names;

            for (auto& n : notes)
                names.add (n.name);

            return names;
        }

        // -1000 .. 1000 Hz around the middle, fine near 0 (a tenth of the way: 0.1 Hz)
        juce::NormalisableRange<float> stepRange()
        {
            return { -1000.0f, 1000.0f,
                     [] (float, float b, float v) { const float x = 2.0f * v - 1.0f; return b * x * x * x * std::abs (x); },
                     [] (float, float b, float v) { const float x = std::pow (std::abs (v) / b, 0.25f); return 0.5f + 0.5f * (v < 0.0f ? -x : x); },
                     [] (float a, float b, float v) { return juce::jlimit (a, b, v); } };
        }

        // 0.02 .. 2000 ms, finer at the short end
        juce::NormalisableRange<float> timeRange()
        {
            return { 0.02f, 2000.0f,
                     [] (float a, float b, float v) { return a + (b - a) * v * v * v; },
                     [] (float a, float b, float v) { return std::cbrt ((v - a) / (b - a)); },
                     [] (float a, float b, float v) { return juce::jlimit (a, b, v); } };
        }

        // Range on a log scale (normalised 0..1 <-> lo..hi)
        juce::NormalisableRange<float> logRange (float lo, float hi)
        {
            return { lo, hi,
                     [] (float from, float to, float v) { return from * std::pow (to / from, v); },
                     [] (float from, float to, float v) { return std::log (v / from) / std::log (to / from); },
                     [] (float from, float to, float v) { return juce::jlimit (from, to, v); } };
        }

        std::function<juce::String (float)> whole (juce::String unit)
        {
            return [unit] (float v) { return juce::String (juce::roundToInt (v)) + unit; };
        }

        // Choice parameter: index <-> name
        std::function<juce::String (float)> choiceText (juce::StringArray names)
        {
            return [names] (float v) { return names[juce::jlimit (0, names.size() - 1, juce::roundToInt (v))]; };
        }

        std::function<float (const juce::String&)> choiceValue (juce::StringArray names)
        {
            return [names] (const juce::String& t) { return (float) juce::jmax (0, names.indexOf (t.trim(), true)); };
        }
    }

    StairwellPlugin::StairwellPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto add = [this] (Knob& k, const char* id, const char* name, float start, juce::NormalisableRange<float> span,
                           std::function<juce::String (float)> text, std::function<float (const juce::String&)> value = nullptr) {
            k.value.referTo (state, id, getUndoManager(), start);
            k.param = addParam (id, name, span, text, value);
            k.param->attachToCurrentValue (k.value);
        };
        auto choice = [&add] (Knob& k, const char* id, const char* name, int start, const juce::StringArray& names) {
            add (k, id, name, (float) start, { 0.0f, (float) names.size() - 1.0f, 1.0f }, choiceText (names), choiceValue (names));
        };

        add (step, "step", "Step", 6.0f, stepRange(), [] (float v) { return juce::String (v, std::abs (v) < 100.0f ? 2 : 1) + " Hz"; });
        choice (sync, "sync", "Sync", noteNames().indexOf ("1/8"), noteNames());
        add (time, "time", "Time", 250.0f, timeRange(), [] (float v) { return juce::String (v, v < 10.0f ? 2 : 1) + " ms"; });
        add (regen, "regen", "Regen", 45.0f, { 0.0f, 100.0f }, whole (" %"));
        add (bassCut, "bassCut", "Bass Cut", 150.0f, logRange (20.0f, 3000.0f), whole (" Hz"));
        add (trebleCut, "trebleCut", "Treble Cut", 6000.0f, logRange (50.0f, 16000.0f), whole (" Hz"));
        choice (sides, "sides", "Sides", 1, sideNames);
        add (blend, "blend", "Blend", 35.0f, { 0.0f, 100.0f }, whole (" %"));
    }

    StairwellPlugin::~StairwellPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    double StairwellPlugin::delaySeconds (double secondsPerQuarter) const
    {
        const double quarters = notes[(size_t) juce::jlimit (0, (int) notes.size() - 1, juce::roundToInt (sync.get()))].quarters;
        return quarters > 0.0 ? juce::jmin (stairwell::maxDelaySeconds, quarters * secondsPerQuarter) : time.get() / 1000.0;
    }

    // Until the repeats are 60 dB down, at most 30 s (from a loop gain of 1 on they never end)
    double StairwellPlugin::getTailLength() const
    {
        const double once = delaySeconds (60.0 / edit.tempoSequence.getBpmAt (te::TimePosition())) + 0.05;
        const double gain = stairwell::loopDrive * stairwell::loopCeiling * regen.get() / 100.0;
        const double times = gain <= 0.001 ? 2.0 : gain >= 0.99 ? 1.0e6 : 2.0 + std::log (0.001) / std::log (gain);
        return juce::jmin (30.0, once * times);
    }

    void StairwellPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        processor.prepare (sampleRate);
        songPosition = std::make_unique<te::tempo::Sequence::Position> (te::createPosition (edit.tempoSequence));
    }

    void StairwellPlugin::deinitialise()
    {
        songPosition.reset();
    }

    void StairwellPlugin::reset()
    {
        processor.reset();
    }

    void StairwellPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        const juce::ScopedNoDenormals noDenormals;
        double quarter = 0.5;

        if (songPosition != nullptr)
        {
            songPosition->set (fc.editTime.getStart());
            quarter = 60.0 / songPosition->getTempo();
        }

        stairwell::Settings s;
        s.stepHz = step.get();
        s.delaySeconds = delaySeconds (quarter);
        s.regen = regen.get() / 100.0;
        s.bassCutHz = bassCut.get();
        s.trebleCutHz = trebleCut.get();
        s.opposite = sides.get() >= 0.5f;
        s.blend = blend.get() / 100.0;
        processor.setSettings (s);

        const int chans = juce::jmin (2, fc.destBuffer->getNumChannels());
        std::array<float*, 2> ptrs {};

        for (int c = 0; c < chans; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), chans, fc.bufferNumSamples);
    }

    void StairwellPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerStairwellPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<StairwellPlugin>();
    }
}
