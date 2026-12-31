#include "Skein.h"

namespace dawd
{
    const char* SkeinPlugin::xmlTypeName = "dawdSkein";

    namespace
    {
        struct NoteValue { const char* name; double quarters; };

        // One round of the wave per note value (D = dotted, T = triplet); 0 = Free (Speed in Hz)
        constexpr std::array<NoteValue, 17> noteValues { {
            { "Free", 0.0 }, { "1/32", 0.125 }, { "1/16T", 1.0 / 6.0 }, { "1/16", 0.25 }, { "1/16D", 0.375 }, { "1/8T", 1.0 / 3.0 }, { "1/8", 0.5 },
            { "1/8D", 0.75 }, { "1/4T", 2.0 / 3.0 }, { "1/4", 1.0 }, { "1/4D", 1.5 }, { "1/2", 2.0 }, { "1/1", 4.0 }, { "2/1", 8.0 }, { "4/1", 16.0 },
            { "8/1", 32.0 }, { "16/1", 64.0 } } };

        const juce::StringArray offOn { "Off", "On" };

        // Order of skein::stacks, skein::Motion and skein::Path
        const juce::StringArray stackNames { "Unison", "Octaves", "Fifths", "Fourths", "Wide Fourths", "Major", "Minor", "Neutral", "Major + Minor", "Sus 2", "Sus 4",
                                             "Dominant 7", "Major 7", "Minor 7", "Augmented", "Diminished", "Whole Tones", "Tritones", "Even", "Odd", "Clang" };
        const juce::StringArray motions { "Sweep", "Through", "Walk" };
        const juce::StringArray paths { "There and Back", "Up", "Down" };

        constexpr int lowestNote = 12, highestNote = 108;   // MIDI notes, C0 = 16.35 Hz

        juce::StringArray noteNames()
        {
            juce::StringArray names;

            for (auto& n : noteValues)
                names.add (n.name);

            return names;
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

        // Note with its frequency: "130.8 Hz C3" (middle C = C4)
        juce::String noteText (float v)
        {
            const int note = juce::roundToInt (v);
            const double hz = 440.0 * std::pow (2.0, (note - 69) / 12.0);
            return juce::String (hz, hz < 1000.0 ? 1 : 0) + " Hz " + juce::MidiMessage::getMidiNoteName (note, true, true, 4);
        }

        // Frequency in Hz: the nearest note
        float noteValue (const juce::String& text)
        {
            return (float) juce::roundToInt (69.0 + 12.0 * std::log2 (juce::jmax (1.0, text.getDoubleValue()) / 440.0));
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

    SkeinPlugin::SkeinPlugin (te::PluginCreationInfo info) : te::Plugin (info)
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
        const juce::NormalisableRange<float> percent { 0.0f, 100.0f };

        add (tune, "tune", "Tune", 48.0f, { (float) lowestNote, (float) highestNote, 1.0f }, noteText, noteValue);
        choice (stack, "stack", "Stack", stackNames.indexOf ("Major"), stackNames);
        add (strands, "strands", "Strands", 4.0f, { 1.0f, (float) skein::maxStrands }, number (2, ""));
        add (spread, "spread", "Spread", 0.0f, percent, number (0, " %"));
        add (regen, "regen", "Regen", 60.0f, percent, number (1, " %"));
        add (soften, "soften", "Soften", 0.0f, percent, number (0, " %"));
        choice (flip, "flip", "Flip", 0, offOn);
        choice (motion, "motion", "Motion", (int) skein::Motion::sweep, motions);
        add (gap, "gap", "Gap", 0.0f, percent, number (0, " %"));
        choice (path, "path", "Path", (int) skein::Path::there, paths);
        add (travel, "travel", "Travel", 10.0f, percent, number (0, " %"));
        choice (rate, "rate", "Rate", 0, noteNames());
        add (speed, "speed", "Speed", 0.3f, logRange (0.01f, 20.0f), number (2, " Hz"));
        add (wide, "wide", "Wide", 50.0f, percent, number (0, " %"));
        add (blend, "blend", "Blend", 50.0f, percent, number (0, " %"));
    }

    SkeinPlugin::~SkeinPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    double SkeinPlugin::getLatencySeconds()
    {
        return skein::Processor::latencySamples / sampleRate;
    }

    // Until the strands are 60 dB down, at most 30 s
    double SkeinPlugin::getTailLength() const
    {
        return juce::jmin (30.0, skein::ringSeconds (regen.get() / 100.0));
    }

    void SkeinPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
        freeNext = -1.0;
        songPosition = std::make_unique<te::tempo::Sequence::Position> (te::createPosition (edit.tempoSequence));
    }

    void SkeinPlugin::deinitialise()
    {
        songPosition.reset();
    }

    void SkeinPlugin::reset()
    {
        processor.reset();
        freeNext = -1.0;
    }

    // Place of the block on the wave and its speed. Note values follow the
    // tempo. Free counts on from block to block, so a moving Speed does not
    // jump; start and seek take song time * Speed.
    skein::Position SkeinPlugin::positionFor (const te::PluginRenderContext& fc)
    {
        // the engine gives the time of the output: the audio coming in is ahead by our own latency
        const double start = fc.editTime.getStart().inSeconds() + getLatencySeconds(), seconds = fc.bufferNumSamples / sampleRate;
        const double quarters = noteValues[(size_t) juce::jlimit (0, (int) noteValues.size() - 1, juce::roundToInt (rate.get()))].quarters;

        if (quarters <= 0.0 || songPosition == nullptr)
        {
            const double hz = speed.get();

            if (std::abs (start - freeNext) > 1.0e-3)
                freeCycles = start * hz;

            const skein::Position pos { freeCycles, hz };
            freeCycles += hz * seconds;
            freeNext = start + seconds;
            return pos;
        }

        freeNext = -1.0;
        songPosition->set (te::TimePosition::fromSeconds (start));
        const double from = songPosition->getPPQTime();
        songPosition->set (te::TimePosition::fromSeconds (start + seconds));
        return { from / quarters, (songPosition->getPPQTime() - from) / seconds / quarters };
    }

    void SkeinPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        const int chans = juce::jmin (2, fc.destBuffer->getNumChannels());

        if (chans != channels)
        {
            processor.prepare (sampleRate, chans);
            channels = chans;
        }

        skein::Settings s;
        s.semitones = tune.get() - lowestNote;
        s.stack = juce::roundToInt (stack.get());
        s.strands = strands.get();
        s.spread = spread.get() / 100.0;
        s.regen = regen.get() / 100.0;
        s.soften = soften.get() / 100.0;
        s.flip = flip.get() >= 0.5f;
        s.motion = (skein::Motion) juce::roundToInt (motion.get());
        s.gap = gap.get() / 100.0;
        s.path = (skein::Path) juce::roundToInt (path.get());
        s.travel = travel.get() / 100.0;
        s.wide = wide.get() / 100.0;
        s.comb = blend.get() / 100.0;
        processor.setSettings (s);

        std::array<float*, 2> ptrs {};

        for (int c = 0; c < chans; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), chans, fc.bufferNumSamples, positionFor (fc));
    }

    void SkeinPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerSkeinPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<SkeinPlugin>();
    }
}
