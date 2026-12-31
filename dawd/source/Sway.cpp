#include "Sway.h"

namespace dawd
{
    const char* SwayPlugin::xmlTypeName = "dawdSway";

    namespace
    {
        struct RateChoice { const char* name; double pulsesPerQuarter; };

        // One pulse per note value (D = dotted, T = triplet); 0 = Free (Speed in Hz)
        constexpr std::array<RateChoice, 17> rates { {
            { "4/1", 0.0625 }, { "2/1", 0.125 }, { "1/1", 0.25 }, { "1/2D", 1.0 / 3.0 }, { "1/2", 0.5 }, { "1/2T", 0.75 }, { "1/4D", 2.0 / 3.0 },
            { "1/4", 1.0 }, { "1/4T", 1.5 }, { "1/8D", 4.0 / 3.0 }, { "1/8", 2.0 }, { "1/8T", 3.0 }, { "1/16D", 8.0 / 3.0 }, { "1/16", 4.0 },
            { "1/16T", 6.0 }, { "1/32", 8.0 }, { "Free", 0.0 } } };
        constexpr int defaultRate = 4;

        // Order of sway::Motion
        const juce::StringArray motions { "Sweep Left", "Sweep Right", "Side to Side", "Steps Left", "Steps Right", "Steps Both",
                                          "Random", "Hit Swap", "Hit Random" };
        const juce::StringArray detectors { "Level", "Gate" };

        juce::StringArray rateNames()
        {
            juce::StringArray names;

            for (auto& r : rates)
                names.add (r.name);

            return names;
        }

        // Range on a log scale (normalised 0..1 <-> lo..hi)
        juce::NormalisableRange<float> logRange (float lo, float hi)
        {
            return { lo, hi,
                     [] (float a, float b, float v) { return a * std::pow (b / a, v); },
                     [] (float a, float b, float v) { return std::log (v / a) / std::log (b / a); },
                     [] (float a, float b, float v) { return juce::jlimit (a, b, v); } };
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
            return v >= 1000.0f ? juce::String (v / 1000.0f, 2) + " s" : juce::String (v, v < 10.0f ? 1 : 0) + " ms";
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

    SwayPlugin::SwayPlugin (te::PluginCreationInfo info) : te::Plugin (info)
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

        choice (motion, "motion", "Motion", (int) sway::Motion::sideToSide, motions);
        choice (rate, "rate", "Rate", defaultRate, rateNames());
        add (speed, "speed", "Speed", 1.0f, logRange (0.1f, 10.0f), number (2, " Hz"));
        add (center, "center", "Center", 0.0f, { -105.0f, 105.0f }, number (0, " deg"));
        add (span, "span", "Span", 180.0f, { 0.0f, 210.0f }, number (0, " deg"));
        add (glide, "glide", "Glide", 50.0f, { 0.0f, 100.0f }, number (0, " %"));
        add (swing, "swing", "Swing", 0.0f, { -100.0f, 100.0f }, number (0, " %"));
        add (shift, "shift", "Shift", 0.0f, { -50.0f, 50.0f }, number (0, " %"));
        add (steps, "steps", "Steps", 3.0f, { 2.0f, 16.0f, 1.0f }, number (0, ""));
        add (hits, "hits", "Hits", 1.0f, { 1.0f, 12.0f, 1.0f }, number (0, ""));
        add (hitLevel, "hitLevel", "Hit Level", -18.0f, { -60.0f, 0.0f }, number (1, " dB"));
        add (hitLowCut, "hitLowCut", "Hit Low Cut", 200.0f, logRange (20.0f, 5000.0f), number (0, " Hz"));
        add (rateFollow, "rateFollow", "Rate Follow", 0.0f, { -3.0f, 3.0f }, number (2, " oct"));
        add (centerFollow, "centerFollow", "Center Follow", 0.0f, { -180.0f, 180.0f }, number (0, " deg"));
        add (spanFollow, "spanFollow", "Span Follow", 0.0f, { -180.0f, 180.0f }, number (0, " deg"));
        add (threshold, "threshold", "Threshold", -20.0f, { -80.0f, 0.0f }, number (1, " dB"));
        add (rise, "rise", "Rise", 50.0f, logRange (0.1f, 5000.0f), milliseconds);
        add (fall, "fall", "Fall", 1000.0f, logRange (0.1f, 5000.0f), milliseconds);
        choice (detector, "detector", "Detector", 0, detectors);
        add (level, "level", "Level", 0.0f, { -48.0f, 48.0f }, number (1, " dB"));
        add (blend, "blend", "Blend", 100.0f, { 0.0f, 100.0f }, number (0, " %"));
    }

    SwayPlugin::~SwayPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    double SwayPlugin::getLatencySeconds()
    {
        return sway::Processor::latencySamples (sampleRate) / sampleRate;
    }

    void SwayPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
        freeNext = -1.0;
        songPosition = std::make_unique<te::tempo::Sequence::Position> (te::createPosition (edit.tempoSequence));
    }

    void SwayPlugin::deinitialise()
    {
        songPosition.reset();
    }

    void SwayPlugin::reset()
    {
        processor.reset();
        freeNext = -1.0;
    }

    // Place of the block in the pattern (pulses since the song start) and
    // its speed. Note values follow tempo changes and ramps. Free counts on
    // from block to block, so a moving Speed does not jump; start and seek
    // take song time * Speed.
    sway::Position SwayPlugin::positionFor (const te::PluginRenderContext& fc)
    {
        // the engine gives the time of the output: the audio coming in is ahead by our own latency
        const double start = fc.editTime.getStart().inSeconds() + getLatencySeconds(), seconds = fc.bufferNumSamples / sampleRate;
        const auto& choice = rates[(size_t) juce::jlimit (0, (int) rates.size() - 1, juce::roundToInt (rate.get()))];
        sway::Position pos;
        pos.running = fc.isPlaying;

        if (choice.pulsesPerQuarter <= 0.0 || songPosition == nullptr)
        {
            const double hz = speed.get();

            if (std::abs (start - freeNext) > 1.0e-3)
                freePulses = start * hz;

            pos.free = true;
            pos.pulses = freePulses;
            pos.pulsesPerSecond = hz;
            freePulses += hz * seconds;
            freeNext = start + seconds;
            return pos;
        }

        freeNext = -1.0;
        songPosition->set (te::TimePosition::fromSeconds (start));
        const double from = songPosition->getPPQTime();
        songPosition->set (te::TimePosition::fromSeconds (start + seconds));
        pos.pulses = from * choice.pulsesPerQuarter;
        pos.pulsesPerSecond = (songPosition->getPPQTime() - from) / seconds * choice.pulsesPerQuarter;
        return pos;
    }

    void SwayPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        const int chans = fc.destBuffer->getNumChannels();

        if (chans != channels)
        {
            processor.prepare (sampleRate, chans);
            channels = chans;
        }

        sway::Settings s;
        s.motion = (sway::Motion) juce::roundToInt (motion.get());
        s.center = center.get();
        s.span = span.get();
        s.glide = glide.get() / 100.0;
        s.swing = swing.get() / 100.0;
        s.shift = shift.get() / 100.0;
        s.steps = juce::roundToInt (steps.get());
        s.hits = juce::roundToInt (hits.get());
        s.hitDb = hitLevel.get();
        s.hitCutHz = hitLowCut.get();
        s.rateFollow = rateFollow.get();
        s.centerFollow = centerFollow.get();
        s.spanFollow = spanFollow.get();
        s.threshDb = threshold.get();
        s.riseMs = rise.get();
        s.fallMs = fall.get();
        s.gate = detector.get() >= 0.5f;
        s.levelDb = level.get();
        s.blend = blend.get() / 100.0;
        processor.setSettings (s);

        std::array<float*, 8> ptrs {};
        const int n = juce::jmin (chans, (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), n, fc.bufferNumSamples, positionFor (fc));
    }

    void SwayPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerSwayPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<SwayPlugin>();
    }
}
