#include "Encore.h"

namespace dawd
{
    const char* EncorePlugin::xmlTypeName = "dawdEncore";

    namespace
    {
        struct NoteChoice { const char* name; double quarters; };

        // D = dotted, T = triplet; 0 = Free (Time in ms)
        constexpr std::array<NoteChoice, 20> notes { {
            { "Free", 0.0 }, { "1/64", 0.0625 }, { "1/32T", 1.0 / 12.0 }, { "1/32", 0.125 }, { "1/16T", 1.0 / 6.0 }, { "1/32D", 0.1875 },
            { "1/16", 0.25 }, { "1/8T", 1.0 / 3.0 }, { "1/16D", 0.375 }, { "1/8", 0.5 }, { "1/4T", 2.0 / 3.0 }, { "1/8D", 0.75 },
            { "1/4", 1.0 }, { "1/2T", 4.0 / 3.0 }, { "1/4D", 1.5 }, { "1/2", 2.0 }, { "1/1T", 8.0 / 3.0 }, { "1/2D", 3.0 },
            { "1/1", 4.0 }, { "1/1D", 6.0 } } };

        // Order of encore::Layout
        const juce::StringArray layouts { "Stereo", "Spread", "Bounce" };
        const juce::StringArray slides { "Off", "On" };

        juce::StringArray noteNames()
        {
            juce::StringArray names;

            for (auto& n : notes)
                names.add (n.name);

            return names;
        }

        juce::StringArray machineNames()
        {
            juce::StringArray names;

            for (auto& s : encore::tuning().styles)
                names.add (s.name);

            return names;
        }

        // 0 .. 2500 ms, finer at the short end
        juce::NormalisableRange<float> timeRange()
        {
            return { 0.0f, (float) encore::maxTimeMs,
                     [] (float, float b, float v) { return b * v * v * v; },
                     [] (float, float b, float v) { return std::cbrt (v / b); },
                     [] (float a, float b, float v) { return juce::jlimit (a, b, v); } };
        }

        // Number with a fixed count of decimals and a unit
        std::function<juce::String (float)> number (int decimals, juce::String unit)
        {
            return [decimals, unit] (float v) {
                return (decimals > 0 ? juce::String (v, decimals) : juce::String (juce::roundToInt (v))) + unit;
            };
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

    EncorePlugin::EncorePlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto add = [this] (Knob& k, const char* id, const char* name, float start, juce::NormalisableRange<float> span,
                           std::function<juce::String (float)> text, std::function<float (const juce::String&)> value = nullptr) {
            k.value.referTo (state, id, getUndoManager(), start);
            k.param = addParam (id, name, span, text, value);
            k.param->attachToCurrentValue (k.value);
        };
        auto choice = [&add] (Knob& k, const char* id, const char* name, const juce::StringArray& names) {
            add (k, id, name, 0.0f, { 0.0f, (float) names.size() - 1.0f, 1.0f }, choiceText (names), choiceValue (names));
        };

        choice (sync, "sync", "Sync", noteNames());
        add (time, "time", "Time", 300.0f, timeRange(), number (1, " ms"));
        choice (machine, "machine", "Machine", machineNames());
        choice (layout, "layout", "Layout", layouts);
        add (repeats, "repeats", "Repeats", 35.0f, { 0.0f, 125.0f }, number (0, " %"));
        add (drive, "drive", "Drive", 0.0f, { 0.0f, 24.0f }, number (1, " dB"));
        add (thin, "thin", "Thin", 0.0f, { 0.0f, 100.0f }, number (0, " %"));
        add (dark, "dark", "Dark", 0.0f, { 0.0f, 100.0f }, number (0, " %"));
        choice (slide, "slide", "Slide", slides);
        add (push, "push", "Push", 0.0f, { -24.0f, 24.0f }, number (1, " dB"));
        add (level, "level", "Level", 0.0f, { -24.0f, 24.0f }, number (1, " dB"));
        add (blend, "blend", "Blend", 30.0f, { 0.0f, 100.0f }, number (0, " %"));
    }

    EncorePlugin::~EncorePlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    // Time of the note at this place in the song; a note longer than the lines is halved until it fits
    double EncorePlugin::timeMs (double songSeconds) const
    {
        const double quarters = notes[(size_t) juce::jlimit (0, (int) notes.size() - 1, juce::roundToInt (sync.get()))].quarters;

        if (quarters <= 0.0 || songPosition == nullptr)
            return time.get();

        constexpr double window = 0.01;
        songPosition->set (te::TimePosition::fromSeconds (songSeconds));
        const double from = songPosition->getPPQTime();
        songPosition->set (te::TimePosition::fromSeconds (songSeconds + window));
        double ms = 1000.0 * quarters * window / juce::jmax (1.0e-6, songPosition->getPPQTime() - from);

        while (ms > encore::maxTimeMs)
            ms *= 0.5;

        return std::round (ms * 1000.0) / 1000.0;
    }

    encore::Settings EncorePlugin::settings() const
    {
        encore::Settings s;
        s.timeMs = time.get();
        s.style = juce::roundToInt (machine.get());
        s.layout = (encore::Layout) juce::jlimit (0, layouts.size() - 1, juce::roundToInt (layout.get()));
        s.slide = slide.get() >= 0.5f;
        s.repeats = repeats.get() / 100.0;
        s.driveDb = drive.get();
        s.thin = thin.get() / 100.0;
        s.dark = dark.get() / 100.0;
        s.pushDb = push.get();
        s.levelDb = level.get();
        s.blend = blend.get() / 100.0;
        return s;
    }

    // Until the repeats are 60 dB down, at most 30 s (from 100 % on they never end)
    double EncorePlugin::getTailLength() const
    {
        const auto s = settings();
        const double once = (sync.get() >= 0.5f ? encore::maxTimeMs : s.timeMs) * 0.001 + 0.15;
        const double times = s.repeats <= 0.0 ? 2.0 : s.repeats >= 0.99 ? 1.0e6 : 2.0 + std::log (0.001) / std::log (s.repeats);
        return juce::jmin (30.0, once * times);
    }

    void EncorePlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
        songPosition = std::make_unique<te::tempo::Sequence::Position> (te::createPosition (edit.tempoSequence));
    }

    void EncorePlugin::deinitialise()
    {
        songPosition.reset();
    }

    void EncorePlugin::reset()
    {
        processor.reset();
    }

    void EncorePlugin::applyToBuffer (const te::PluginRenderContext& fc)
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

        auto now = settings();
        now.timeMs = timeMs (fc.editTime.getStart().inSeconds());
        processor.setSettings (now);

        std::array<float*, 8> ptrs {};
        const int n = juce::jmin (chans, (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), n, fc.bufferNumSamples);
    }

    void EncorePlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerEncorePlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<EncorePlugin>();
    }
}
