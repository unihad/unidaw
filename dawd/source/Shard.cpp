#include "Shard.h"

namespace dawd
{
    const char* ShardPlugin::xmlTypeName = "dawdShard";

    namespace
    {
        struct NoteValue { const char* name; double quarters; };

        // D = dotted, T = triplet; 0 = Free (Grain and Delay in ms)
        constexpr std::array<NoteValue, 17> noteValues { {
            { "Free", 0.0 }, { "1/64", 1.0 / 16.0 }, { "1/32T", 1.0 / 12.0 }, { "1/32", 0.125 }, { "1/16T", 1.0 / 6.0 }, { "1/16", 0.25 }, { "1/16D", 0.375 },
            { "1/8T", 1.0 / 3.0 }, { "1/8", 0.5 }, { "1/8D", 0.75 }, { "1/4T", 2.0 / 3.0 }, { "1/4", 1.0 }, { "1/4D", 1.5 },
            { "1/2", 2.0 }, { "1/2D", 3.0 }, { "1/1", 4.0 }, { "2/1", 8.0 } } };

        const juce::StringArray offOn { "Off", "On" };

        // Order of shard::Routing and shard::DuckTarget
        const juce::StringArray routings { "Turn", "Apart", "Bounce" };
        const juce::StringArray duckTargets { "Output", "Regen", "Both" };

        juce::StringArray noteNames()
        {
            juce::StringArray names;

            for (auto& n : noteValues)
                names.add (n.name);

            return names;
        }

        int noteIndex (const char* name)
        {
            for (size_t i = 0; i < noteValues.size(); ++i)
                if (juce::String (noteValues[i].name) == name)
                    return (int) i;

            return 0;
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

    ShardPlugin::ShardPlugin (te::PluginCreationInfo info) : te::Plugin (info)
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
        juce::NormalisableRange<float> spreadRange { 0.0f, 3600.0f };
        spreadRange.setSkewForCentre (100.0f);

        add (grain, "grain", "Grain", 250.0f, logRange (1.0f, (float) shard::maxGrainMs), milliseconds);
        add (delay, "delay", "Delay", 100.0f, logRange (1.0f, (float) shard::maxDelayMs), milliseconds);
        choice (grainSync, "grainSync", "Grain Sync", noteIndex ("1/8"), noteNames());
        choice (delaySync, "delaySync", "Delay Sync", noteIndex ("1/4"), noteNames());
        add (pitch, "pitch", "Pitch", 0.0f, { -36.0f, 36.0f }, number (2, " st"));
        add (spread, "spread", "Spread", 10.0f, spreadRange, number (0, " ct"));
        add (grainSkew, "grainSkew", "Grain Skew", 0.0f, { 0.0f, 100.0f }, number (0, " %"));
        add (delaySkew, "delaySkew", "Delay Skew", 0.0f, { 0.0f, 100.0f }, number (0, " %"));
        choice (reverse, "reverse", "Reverse", 1, offOn);
        add (regen, "regen", "Regen", 25.0f, { 0.0f, 100.0f }, number (0, " %"));
        choice (routing, "routing", "Routing", (int) shard::Routing::turn, routings);
        add (smooth, "smooth", "Smooth", 20.0f, logRange (1.0f, 2000.0f), milliseconds);
        add (lowCut, "lowCut", "Low Cut", 6.0f, logRange (6.0f, 5000.0f), number (0, " Hz"));
        add (highCut, "highCut", "High Cut", 20000.0f, logRange (500.0f, 20000.0f), number (0, " Hz"));
        add (duck, "duck", "Duck", 0.0f, { -60.0f, 60.0f }, number (1, " dB"));
        add (threshold, "threshold", "Threshold", -40.0f, { -60.0f, 0.0f }, number (1, " dB"));
        add (attack, "attack", "Attack", 100.0f, logRange (0.1f, 5000.0f), milliseconds);
        add (release, "release", "Release", 500.0f, logRange (0.1f, 5000.0f), milliseconds);
        choice (duckTarget, "duckTarget", "Duck Target", (int) shard::DuckTarget::output, duckTargets);
        add (input, "input", "Input", 0.0f, { -24.0f, 24.0f }, number (1, " dB"));
        add (output, "output", "Output", 0.0f, { -24.0f, 24.0f }, number (1, " dB"));
        add (blend, "blend", "Blend", 40.0f, { 0.0f, 100.0f }, number (0, " %"));
    }

    ShardPlugin::~ShardPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    // Until the repeats are 60 dB down, at most 30 s
    double ShardPlugin::getTailLength() const
    {
        const double quarter = 60.0 / edit.tempoSequence.getBpmAt (te::TimePosition());
        const auto s = settingsFor (quarter);
        const double repeat = (s.delayMs + s.grainMs + s.smoothMs) / 1000.0;
        const double back = juce::jlimit (0.001, 0.99, s.regen);
        return juce::jmin (30.0, repeat * (2.0 - 3.0 / std::log10 (back)));
    }

    void ShardPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        if (! prepared || info.sampleRate != sampleRate)
        {
            sampleRate = info.sampleRate;
            processor.prepare (sampleRate);
            prepared = true;
        }

        processor.reset();   // every render starts empty

        songPosition = std::make_unique<te::tempo::Sequence::Position> (te::createPosition (edit.tempoSequence));
    }

    void ShardPlugin::deinitialise()
    {
        songPosition.reset();
    }

    void ShardPlugin::reset()
    {
        processor.reset();
    }

    // Note values follow the tempo (a synced Grain puts the grains on the song grid); Free = Grain and Delay in ms
    shard::Settings ShardPlugin::settingsFor (double secondsPerQuarter) const
    {
        shard::Settings s;
        const double grainQuarters = quartersOf (grainSync.get()), delayQuarters = quartersOf (delaySync.get());
        s.sync = grainQuarters > 0.0;
        s.grainMs = s.sync ? juce::jlimit (1.0, shard::maxGrainMs, grainQuarters * secondsPerQuarter * 1000.0) : grain.get();
        s.delayMs = delayQuarters > 0.0 ? juce::jlimit (0.0, shard::maxDelayMs, delayQuarters * secondsPerQuarter * 1000.0) : delay.get();
        s.pitch = pitch.get();
        s.spread = spread.get();
        s.grainSkew = grainSkew.get() / 100.0;
        s.delaySkew = delaySkew.get() / 100.0;
        s.reverse = juce::roundToInt (reverse.get()) == 1;
        s.regen = regen.get() / 100.0;
        s.routing = (shard::Routing) juce::jlimit (0, 2, juce::roundToInt (routing.get()));
        s.smoothMs = smooth.get();
        s.lowCutHz = lowCut.get();
        s.highCutHz = highCut.get();
        s.duckDb = duck.get();
        s.thresholdDb = threshold.get();
        s.attackMs = attack.get();
        s.releaseMs = release.get();
        s.target = (shard::DuckTarget) juce::jlimit (0, 2, juce::roundToInt (duckTarget.get()));
        s.inputDb = input.get();
        s.outputDb = output.get();
        s.blend = blend.get() / 100.0;
        return s;
    }

    void ShardPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        const int chans = juce::jmin (2, fc.destBuffer->getNumChannels());
        double quarter = 0.5, songSamples = fc.editTime.getStart().inSeconds() * sampleRate;

        // synced grains count on the song grid: the place of the block in quarters, in samples of the tempo here
        if (songPosition != nullptr)
        {
            songPosition->set (fc.editTime.getStart());
            quarter = 60.0 / songPosition->getTempo();
            songSamples = songPosition->getPPQTime() * quarter * sampleRate;
        }

        processor.setSettings (settingsFor (quarter));

        std::array<float*, 2> ptrs {};

        for (int c = 0; c < chans; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), chans, fc.bufferNumSamples, songSamples);
    }

    void ShardPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerShardPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<ShardPlugin>();
    }
}
