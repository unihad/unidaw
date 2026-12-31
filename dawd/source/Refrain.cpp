#include "Refrain.h"

namespace dawd
{
    const char* RefrainPlugin::xmlTypeName = "dawdRefrain";

    namespace
    {
        // Order of refrain::Mode
        const juce::StringArray layouts { "Single", "Dual", "Bounce", "Rhythm" };
        const juce::StringArray offOn { "Off", "On" };

        struct NoteValue { juce::String name; double quarters; };

        // Free (Time in ms), then 1/1 to 1/64, each dotted (D), straight and as a triplet (T)
        const std::vector<NoteValue>& noteValues()
        {
            static const std::vector<NoteValue> all = [] {
                std::vector<NoteValue> v { { "Free", 0.0 } };

                for (int part = 1; part <= 64; part *= 2)
                {
                    const juce::String name = "1/" + juce::String (part);
                    v.push_back ({ name + "D", 6.0 / part });
                    v.push_back ({ name, 4.0 / part });
                    v.push_back ({ name + "T", 8.0 / 3.0 / part });
                }

                return v;
            }();

            return all;
        }

        juce::StringArray noteNames()
        {
            juce::StringArray names;

            for (auto& n : noteValues())
                names.add (n.name);

            return names;
        }

        juce::StringArray machineNames()
        {
            juce::StringArray names;

            for (auto& s : refrain::styles())
                names.add (s.name);

            return names;
        }

        // 0 .. 15 s with 100 ms half way: fine steps where the short times are
        juce::NormalisableRange<float> timeRange()
        {
            constexpr double top = refrain::maxTimeMs, middle = 100.0, base = top / middle - 1.0;   // middle * (base ^ 2 - 1) / (base - 1) = top
            return { 0.0f, (float) top,
                     [] (float, float, float v) { return (float) (middle / (base - 1.0) * (std::pow (base, 2.0 * v) - 1.0)); },
                     [] (float, float, float ms) { return (float) (std::log (ms * (base - 1.0) / middle + 1.0) / (2.0 * std::log (base))); },
                     [] (float lo, float hi, float v) { return juce::jlimit (lo, hi, v); } };
        }

        // Number with a fixed count of decimals and a unit
        std::function<juce::String (float)> number (int decimals, juce::String unit)
        {
            return [decimals, unit] (float v) {
                return (decimals > 0 ? juce::String (v, decimals) : juce::String (juce::roundToInt (v))) + unit;
            };
        }

        juce::String milliseconds (float v)
        {
            return v >= 1000.0f ? juce::String (v / 1000.0f, 2) + " s" : juce::String (v, v < 100.0f ? 1 : 0) + " ms";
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

    RefrainPlugin::RefrainPlugin (te::PluginCreationInfo info) : te::Plugin (info)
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
        const auto notes = noteNames();

        choice (machine, "machine", "Machine", 1, machineNames());
        choice (layout, "layout", "Layout", 0, layouts);
        choice (sync1, "sync1", "Sync 1", notes.indexOf ("1/8D"), notes);
        add (time1, "time1", "Time 1", 375.0f, timeRange(), milliseconds);
        choice (sync2, "sync2", "Sync 2", notes.indexOf ("1/4"), notes);
        add (time2, "time2", "Time 2", 500.0f, timeRange(), milliseconds);
        add (repeats, "repeats", "Repeats", 35.0f, { 0.0f, 125.0f }, number (0, " %"));
        add (drive, "drive", "Drive", 0.0f, { 0.0f, 24.0f }, number (1, " dB"));
        add (thin, "thin", "Thin", 0.0f, { 0.0f, 100.0f }, number (0, " %"));
        add (dark, "dark", "Dark", 0.0f, { 0.0f, 100.0f }, number (0, " %"));
        add (swing, "swing", "Swing", 0.0f, { -25.0f, 25.0f }, number (1, " %"));
        add (lag, "lag", "Lag", 0.0f, { -25.0f, 25.0f }, number (1, " %"));
        choice (scatter, "scatter", "Scatter", 0, offOn);
        add (steps, "steps", "Steps", 4.0f, { 1.0f, (float) refrain::maxSteps, 1.0f }, number (0, ""));
        add (fade, "fade", "Fade", 10.0f, { 0.0f, 40.0f }, number (1, " dB"));
        add (push, "push", "Push", 0.0f, { -24.0f, 24.0f }, number (1, " dB"));
        add (level, "level", "Level", 0.0f, { -24.0f, 24.0f }, number (1, " dB"));
        add (blend, "blend", "Blend", 35.0f, { 0.0f, 100.0f }, number (0, " %"));
    }

    RefrainPlugin::~RefrainPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    double RefrainPlugin::timeMs (const Knob& sync, const Knob& time, double quarterMs) const
    {
        const auto& notes = noteValues();
        const double quarters = notes[(size_t) juce::jlimit (0, (int) notes.size() - 1, juce::roundToInt (sync.get()))].quarters;
        return juce::jmin (refrain::maxTimeMs, quarters > 0.0 ? quarters * quarterMs : (double) time.get());
    }

    refrain::Settings RefrainPlugin::settings (double quarterMs, double quartersPerBar) const
    {
        refrain::Settings s;
        s.style = juce::roundToInt (machine.get());
        s.mode = (refrain::Mode) juce::jlimit (0, layouts.size() - 1, juce::roundToInt (layout.get()));
        s.time1Ms = timeMs (sync1, time1, quarterMs);
        s.time2Ms = timeMs (sync2, time2, quarterMs);
        s.barMs = quarterMs * quartersPerBar;
        s.repeats = repeats.get() / 100.0;
        s.driveDb = drive.get();
        s.lowCut = thin.get() / 100.0;
        s.highCut = dark.get() / 100.0;
        s.swing = swing.get() / 100.0;
        s.lagMs = lag.get() / 100.0 * quarterMs;
        s.scatter = scatter.get() >= 0.5f;
        s.steps = juce::roundToInt (steps.get());
        s.fadeDb = fade.get();
        s.inputDb = push.get();
        s.outputDb = level.get();
        s.blend = blend.get() / 100.0;
        return s;
    }

    // Until the echoes are 60 dB down, at most 30 s (from 100 % on they never end)
    double RefrainPlugin::getTailLength() const
    {
        const auto tempo = edit.tempoSequence.getTempo (0);
        const auto s = settings (tempo != nullptr ? 60000.0 / tempo->getBpm() : 500.0, 4.0);
        const double once = 0.001 * (s.mode == refrain::Mode::rhythm ? s.barMs : s.mode == refrain::Mode::single ? s.time1Ms : juce::jmax (s.time1Ms, s.time2Ms)) + 0.3;
        const double times = s.repeats <= 0.0 ? 2.0 : s.repeats >= 0.99 ? 1.0e6 : 2.0 + std::log (0.001) / std::log (s.repeats);
        return juce::jmin (30.0, once * times);
    }

    void RefrainPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        processor.prepare (sampleRate);
        songPosition = std::make_unique<te::tempo::Sequence::Position> (te::createPosition (edit.tempoSequence));
    }

    void RefrainPlugin::deinitialise()
    {
        songPosition.reset();
    }

    void RefrainPlugin::reset()
    {
        processor.reset();
    }

    void RefrainPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0 || songPosition == nullptr)
            return;

        const juce::ScopedNoDenormals noDenormals;

        // Length of a quarter and of a bar at this place in the song
        const double start = fc.editTime.getStart().inSeconds(), seconds = fc.bufferNumSamples / sampleRate;
        songPosition->set (te::TimePosition::fromSeconds (start));
        const double from = songPosition->getPPQTime();
        const auto signature = songPosition->getTimeSignature();
        songPosition->set (te::TimePosition::fromSeconds (start + seconds));
        const double quarters = songPosition->getPPQTime() - from;
        const double quarterMs = quarters > 0.0 ? juce::jlimit (50.0, 3000.0, 1000.0 * seconds / quarters) : 500.0;
        processor.setSettings (settings (quarterMs, 4.0 * signature.numerator / juce::jmax (1, (int) signature.denominator)));

        std::array<float*, 2> ptrs {};
        const int n = juce::jmin (fc.destBuffer->getNumChannels(), (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), n, fc.bufferNumSamples);
    }

    void RefrainPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerRefrainPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<RefrainPlugin>();
    }
}
