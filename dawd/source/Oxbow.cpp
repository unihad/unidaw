#include "Oxbow.h"

namespace dawd
{
    const char* OxbowPlugin::xmlTypeName = "dawdOxbow";

    namespace
    {
        struct NoteValue { const char* name; double quarters; };

        // D = dotted, T = triplet; 0 = Free (Time in ms, Wobble Speed in Hz)
        constexpr std::array<NoteValue, 17> noteValues { {
            { "Free", 0.0 }, { "1/32", 0.125 }, { "1/16T", 1.0 / 6.0 }, { "1/16", 0.25 }, { "1/16D", 0.375 }, { "1/8T", 1.0 / 3.0 }, { "1/8", 0.5 },
            { "1/8D", 0.75 }, { "1/4T", 2.0 / 3.0 }, { "1/4", 1.0 }, { "1/4D", 1.5 }, { "1/2T", 4.0 / 3.0 }, { "1/2", 2.0 }, { "1/2D", 3.0 },
            { "1/1", 4.0 }, { "2/1", 8.0 }, { "4/1", 16.0 } } };

        const juce::StringArray offOn { "Off", "On" };
        const juce::StringArray stretches { "1x", "2x", "4x", "8x" };
        const juce::StringArray filters { "Loop", "Output" };

        // Order of oxbow::Routing and oxbow::Wave
        const juce::StringArray routings { "Shared", "Split", "Diffuse", "Chain", "Crossed", "Bounce" };
        const juce::StringArray waves { "Triangle", "Square", "Sine", "Ramp Up", "Ramp Down" };

        constexpr float silentDb = -60.0f;   // Level at its lower end: off
        constexpr float openLowCut = 5.0f;   // Low Cut at its lower end: off

        juce::StringArray noteNames()
        {
            juce::StringArray names;

            for (auto& n : noteValues)
                names.add (n.name);

            return names;
        }

        double quartersOf (float value)
        {
            return noteValues[(size_t) juce::jlimit (0, (int) noteValues.size() - 1, juce::roundToInt (value))].quarters;
        }

        // Range on a log scale (normalised 0..1 <-> lo..hi)
        juce::NormalisableRange<float> logRange (float lo, float hi)
        {
            return { lo, hi,
                     [] (float from, float to, float v) { return from * std::pow (to / from, v); },
                     [] (float from, float to, float v) { return std::log (v / from) / std::log (to / from); },
                     [] (float from, float to, float v) { return juce::jlimit (from, to, v); } };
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
            return juce::String (v, v < 100.0f ? 1 : 0) + " ms";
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

    OxbowPlugin::OxbowPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto add = [this] (Knob& k, const juce::String& id, const juce::String& name, float start, juce::NormalisableRange<float> range,
                           std::function<juce::String (float)> text, std::function<float (const juce::String&)> value = nullptr) {
            k.value.referTo (state, juce::Identifier (id), getUndoManager(), start);
            k.param = addParam (id, name, range, text, value);
            k.param->attachToCurrentValue (k.value);
        };
        auto choice = [&add] (Knob& k, const juce::String& id, const juce::String& name, int start, const juce::StringArray& names) {
            add (k, id, name, (float) start, { 0.0f, (float) names.size() - 1.0f, 1.0f }, choiceText (names), choiceValue (names));
        };
        juce::NormalisableRange<float> levelRange { silentDb, 0.0f };
        levelRange.setSkewForCentre (-12.0f);

        add (a.time, "timeA", "Time A", 300.0f, logRange (1.0f, (float) oxbow::maxTimeMs), milliseconds);
        choice (a.sync, "syncA", "Sync A", 0, noteNames());
        add (b.time, "timeB", "Time B", 450.0f, logRange (1.0f, (float) oxbow::maxTimeMs), milliseconds);
        choice (b.sync, "syncB", "Sync B", 0, noteNames());
        choice (stretch, "stretch", "Stretch", 0, stretches);
        add (clock, "clock", "Clock", 100.0f, { 100.0f, 200.0f }, number (1, " %"));
        add (drive, "drive", "Drive", 0.0f, { 0.0f, 32.0f }, number (1, " dB"));
        choice (routing, "routing", "Routing", (int) oxbow::Routing::split, routings);
        add (a.regen, "regenA", "Regen A", 35.0f, { 0.0f, 125.0f }, number (0, " %"));
        add (b.regen, "regenB", "Regen B", 35.0f, { 0.0f, 125.0f }, number (0, " %"));
        choice (hold, "hold", "Hold", 0, offOn);
        add (a.level, "levelA", "Level A", 0.0f, levelRange, number (1, " dB"));
        add (b.level, "levelB", "Level B", 0.0f, levelRange, number (1, " dB"));
        add (a.pan, "panA", "Pan A", -100.0f, { -100.0f, 100.0f }, number (0, " %"));
        add (b.pan, "panB", "Pan B", 100.0f, { -100.0f, 100.0f }, number (0, " %"));
        choice (a.flip, "flipA", "Flip A", 0, offOn);
        choice (b.flip, "flipB", "Flip B", 0, offOn);
        add (wobble, "wobble", "Wobble", 0.0f, { 0.0f, 100.0f }, number (1, " %"));
        choice (rate, "wobbleRate", "Wobble Rate", 0, noteNames());
        add (speed, "wobbleSpeed", "Wobble Speed", 0.5f, logRange (0.02f, 20.0f), number (2, " Hz"));
        choice (wave, "wobbleWave", "Wobble Wave", (int) oxbow::Wave::triangle, waves);
        add (a.wobble, "wobbleA", "Wobble A", 100.0f, { -100.0f, 100.0f }, number (0, " %"));
        add (b.wobble, "wobbleB", "Wobble B", 100.0f, { -100.0f, 100.0f }, number (0, " %"));
        add (highCut, "highCut", "High Cut", 4300.0f, logRange (500.0f, 16000.0f), number (0, " Hz"));
        add (lowCut, "lowCut", "Low Cut", openLowCut, logRange (openLowCut, 1000.0f), number (0, " Hz"));
        choice (filter, "filter", "Filter", 0, filters);
        add (blend, "blend", "Blend", 35.0f, { 0.0f, 100.0f }, number (0, " %"));
    }

    OxbowPlugin::~OxbowPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    double OxbowPlugin::getLatencySeconds()
    {
        return oxbow::Processor::latencySamples / sampleRate;
    }

    // Until the repeats of the longer delay are 60 dB down, at most 30 s
    double OxbowPlugin::getTailLength() const
    {
        const double quarter = 60.0 / edit.tempoSequence.getBpmAt (te::TimePosition());
        const double repeat = juce::jmax (lineFor (a, quarter).timeMs, lineFor (b, quarter).timeMs) / 1000.0 * (1 << juce::roundToInt (stretch.get()));
        const double back = juce::jlimit (0.001, 0.99, juce::jmax (a.regen.get(), b.regen.get()) / 100.0);
        return juce::jmin (30.0, repeat * (2.0 - 3.0 / std::log10 (back)));
    }

    void OxbowPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
        freeNext = -1.0;
        songPosition = std::make_unique<te::tempo::Sequence::Position> (te::createPosition (edit.tempoSequence));
    }

    void OxbowPlugin::deinitialise()
    {
        songPosition.reset();
    }

    void OxbowPlugin::reset()
    {
        processor.reset();
        freeNext = -1.0;
    }

    // Place of the block in the wobble and its speed. Note values follow the
    // tempo. Free counts on from block to block, so a moving Wobble Speed
    // does not jump; start and seek take song time * speed.
    OxbowPlugin::Turns OxbowPlugin::turnsFor (const te::PluginRenderContext& fc)
    {
        // the engine gives the time of the output: the audio coming in is ahead by our own latency
        const double start = fc.editTime.getStart().inSeconds() + getLatencySeconds(), seconds = fc.bufferNumSamples / sampleRate;
        const double quarters = quartersOf (rate.get());

        if (quarters <= 0.0 || songPosition == nullptr)
        {
            const double hz = speed.get();

            if (std::abs (start - freeNext) > 1.0e-3)
                freeTurns = start * hz;

            const Turns turns { freeTurns, hz };
            freeTurns += hz * seconds;
            freeNext = start + seconds;
            return turns;
        }

        freeNext = -1.0;
        songPosition->set (te::TimePosition::fromSeconds (start));
        const double from = songPosition->getPPQTime();
        songPosition->set (te::TimePosition::fromSeconds (start + seconds));
        return { from / quarters, (songPosition->getPPQTime() - from) / seconds / quarters };
    }

    // Time with a note value: the delay that comes out has that length, also
    // with Stretch and Clock, as far as the memory reaches
    oxbow::Line OxbowPlugin::lineFor (const LineKnobs& k, double secondsPerQuarter) const
    {
        oxbow::Line l;
        const double quarters = quartersOf (k.sync.get());
        l.timeMs = quarters <= 0.0 ? k.time.get()
                                   : juce::jlimit (1.0, oxbow::maxTimeMs, quarters * secondsPerQuarter * 1000.0 * clock.get() / 100.0 / (1 << juce::roundToInt (stretch.get())));
        l.feedback = k.regen.get() / 100.0;
        l.level = k.level.get() <= silentDb ? 0.0 : std::pow (10.0, k.level.get() / 20.0);
        l.pan = k.pan.get() / 100.0;
        l.flip = juce::roundToInt (k.flip.get()) == 1;
        l.wobble = k.wobble.get() / 100.0;
        return l;
    }

    void OxbowPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        const int chans = juce::jmin (2, fc.destBuffer->getNumChannels());

        if (chans != channels)
        {
            processor.prepare (sampleRate, chans);
            channels = chans;
        }

        double quarter = 0.5;

        if (songPosition != nullptr)
        {
            songPosition->set (fc.editTime.getStart());
            quarter = 60.0 / songPosition->getTempo();
        }

        oxbow::Settings s;
        s.a = lineFor (a, quarter);
        s.b = lineFor (b, quarter);
        s.stretch = 1 << juce::roundToInt (stretch.get());
        s.clock = clock.get() / 100.0;
        s.driveDb = drive.get();
        s.routing = (oxbow::Routing) juce::roundToInt (routing.get());
        s.wobble = wobble.get() / 100.0;
        s.wave = (oxbow::Wave) juce::roundToInt (wave.get());
        s.hold = juce::roundToInt (hold.get()) == 1;
        s.highCutHz = highCut.get();
        s.lowCutHz = lowCut.get() <= openLowCut ? 0.1 : lowCut.get();
        s.filterOutput = juce::roundToInt (filter.get()) == 1;
        s.blend = blend.get() / 100.0;
        processor.setSettings (s);

        std::array<float*, 2> ptrs {};

        for (int c = 0; c < chans; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        const auto turns = turnsFor (fc);
        processor.process (ptrs.data(), chans, fc.bufferNumSamples, turns.at, turns.perSecond);
    }

    void OxbowPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerOxbowPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<OxbowPlugin>();
    }
}
