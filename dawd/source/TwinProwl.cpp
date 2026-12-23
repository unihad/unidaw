#include "TwinProwl.h"

namespace dawd
{
    const char* TwinProwlPlugin::xmlTypeName = "dawdTwinProwl";

    namespace
    {
        struct RateChoice { const char* name; double pulsesPerQuarter; };

        // One pulse per note value (D = dotted, T = triplet); 0 = Free (Speed in Hz)
        constexpr std::array<RateChoice, 17> rates { {
            { "4/1", 0.0625 }, { "2/1", 0.125 }, { "1/1", 0.25 }, { "1/2D", 1.0 / 3.0 }, { "1/2", 0.5 }, { "1/2T", 0.75 }, { "1/4D", 2.0 / 3.0 },
            { "1/4", 1.0 }, { "1/4T", 1.5 }, { "1/8D", 4.0 / 3.0 }, { "1/8", 2.0 }, { "1/8T", 3.0 }, { "1/16D", 8.0 / 3.0 }, { "1/16", 4.0 },
            { "1/16T", 6.0 }, { "1/32", 8.0 }, { "Free", 0.0 } } };
        constexpr int defaultRate = 7;

        // Rate Free (measured): the wave runs at Speed rounded to 0.01 Hz, the
        // value the knob shows, and is this far ahead at the song start
        constexpr double freeLeadSeconds = 0.5256;

        double freeHz (double speed) { return std::round (speed * 100.0) / 100.0; }

        // Order of filter::Shape, motion::Source, motion::Wave and filter::Color
        const juce::StringArray shapes { "Low Pass", "Band Pass", "High Pass", "Notch" };
        const juce::StringArray routings { "Series", "Parallel" };
        const juce::StringArray poleCounts { "2", "4", "6", "8" };
        const juce::StringArray motions { "Wave", "Random", "Follow", "Hit Random", "Hit Envelope" };
        const juce::StringArray waves { "Sine", "Triangle", "Peak", "Ramp Up", "Ramp Down", "Trapezoid", "Square" };
        const juce::StringArray colors { "Clean", "Warm", "Soft" };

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

    TwinProwlPlugin::TwinProwlPlugin (te::PluginCreationInfo info) : te::Plugin (info)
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

        juce::NormalisableRange<float> resonanceRange { 0.0f, 150.0f };
        resonanceRange.setSkewForCentre (15.0f);

        choice (routing, "routing", "Routing", 1, routings);

        for (size_t i = 0; i < 2; ++i)
        {
            auto& f = filters[i];
            const auto n = juce::String (i + 1);
            auto id = [n] (const char* base) { return base + n; };
            auto name = [n] (const char* base) { return base + (" " + n); };
            auto knob = [&] (Knob& k, const char* base, const char* text, float start, juce::NormalisableRange<float> range,
                             std::function<juce::String (float)> toText, std::function<float (const juce::String&)> value = nullptr) {
                add (k, id (base).toRawUTF8(), name (text).toRawUTF8(), start, range, toText, value);
            };

            knob (f.shape, "shape", "Shape", (float) i, { 0.0f, (float) shapes.size() - 1.0f, 1.0f }, choiceText (shapes), choiceValue (shapes));
            // by value, not by index: "4" is the text of the second choice
            knob (f.poles, "poles", "Poles", 0.0f, { 0.0f, 3.0f, 1.0f }, choiceText (poleCounts),
                  [] (const juce::String& t) { return (float) juce::jlimit (0, 3, t.getIntValue() / 2 - 1); });
            knob (f.cutoff, "cutoff", "Cutoff", i == 0 ? 300.0f : 1200.0f, logRange (20.0f, 20000.0f), number (0, " Hz"));
            knob (f.resonance, "resonance", "Resonance", 10.0f, resonanceRange, number (1, " dB"));
            knob (f.level, "level", "Level", 0.0f, { -24.0f, 24.0f }, number (1, " dB"));
            knob (f.cutoffMotion, "cutoffMotion", "Cutoff Motion", 4.0f, { -10.0f, 10.0f }, number (2, " oct"));
            knob (f.resonanceMotion, "resonanceMotion", "Resonance Motion", 0.0f, { -60.0f, 60.0f }, number (1, " dB"));
            knob (f.levelMotion, "levelMotion", "Level Motion", 0.0f, { -60.0f, 60.0f }, number (1, " dB"));
        }

        add (shift, "shift", "Shift", 0.0f, { -5.0f, 5.0f }, number (2, " oct"));
        choice (motion, "motion", "Motion", (int) motion::Source::follow, motions);
        add (depth, "depth", "Depth", 50.0f, { 0.0f, 100.0f }, number (0, " %"));
        choice (rate, "rate", "Rate", defaultRate, rateNames());
        add (speed, "speed", "Speed", 1.0f, logRange (0.05f, 100.0f), number (2, " Hz"));
        choice (wave, "wave", "Wave", 0, waves);
        add (swing, "swing", "Swing", 0.0f, { -100.0f, 100.0f }, number (0, " %"));
        add (glide, "glide", "Glide", 50.0f, { 0.0f, 100.0f }, number (0, " %"));
        add (threshold, "threshold", "Threshold", -30.0f, { -60.0f, 0.0f }, number (1, " dB"));
        add (sensitivity, "sensitivity", "Sensitivity", 12.0f, { 0.0f, 48.0f }, number (1, " dB"));
        add (attack, "attack", "Attack", 20.0f, logRange (0.1f, 5000.0f), milliseconds);
        add (decay, "decay", "Decay", 200.0f, logRange (0.1f, 5000.0f), milliseconds);
        add (sustain, "sustain", "Sustain", 50.0f, { -100.0f, 100.0f }, number (0, " %"));
        add (release, "release", "Release", 300.0f, logRange (0.1f, 5000.0f), milliseconds);
        add (input, "input", "Input", 0.0f, { -24.0f, 24.0f }, number (1, " dB"));
        add (output, "output", "Output", 0.0f, { -24.0f, 24.0f }, number (1, " dB"));
        choice (color, "color", "Color", (int) filter::Color::soft, colors);
        add (blend, "blend", "Blend", 100.0f, { 0.0f, 100.0f }, number (0, " %"));
    }

    TwinProwlPlugin::~TwinProwlPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    double TwinProwlPlugin::getLatencySeconds()
    {
        return twinprowl::Processor::latencySamples / sampleRate;
    }

    void TwinProwlPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
        freeNext = -1.0;
        songPosition = std::make_unique<te::tempo::Sequence::Position> (te::createPosition (edit.tempoSequence));
    }

    void TwinProwlPlugin::deinitialise()
    {
        songPosition.reset();
    }

    void TwinProwlPlugin::reset()
    {
        processor.reset();
        freeNext = -1.0;
    }

    // Place of the block in the pattern (pulses since the song start) and
    // its speed. Note values follow tempo changes and ramps. Free counts on
    // from block to block, so a moving Speed does not jump; start and seek
    // take (song time + lead) * Speed.
    twinprowl::Position TwinProwlPlugin::positionFor (const te::PluginRenderContext& fc)
    {
        // the engine gives the time of the output: the audio coming in is ahead by our own latency
        const double start = fc.editTime.getStart().inSeconds() + getLatencySeconds(), seconds = fc.bufferNumSamples / sampleRate;
        const auto& choice = rates[(size_t) juce::jlimit (0, (int) rates.size() - 1, juce::roundToInt (rate.get()))];
        twinprowl::Position pos;

        if (choice.pulsesPerQuarter <= 0.0 || songPosition == nullptr)
        {
            const double hz = freeHz (speed.get());

            if (std::abs (start - freeNext) > 1.0e-3)
                freePulses = (start + freeLeadSeconds) * hz;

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

    void TwinProwlPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        const int chans = fc.destBuffer->getNumChannels();

        if (chans != channels)
        {
            processor.prepare (sampleRate, chans);
            channels = chans;
        }

        twinprowl::Settings s;
        s.parallel = routing.get() >= 0.5f;
        s.shift = shift.get();
        s.depth = depth.get() / 100.0;

        for (size_t i = 0; i < 2; ++i)
        {
            const auto& f = filters[i];
            auto& t = s.filters[i];
            t.shape = (filter::Shape) juce::roundToInt (f.shape.get());
            t.poles = 2 * juce::roundToInt (f.poles.get()) + 2;
            t.cutoffHz = f.cutoff.get();
            t.resonanceDb = f.resonance.get();
            t.levelDb = f.level.get();
            t.cutoffMotion = f.cutoffMotion.get();
            t.resonanceMotion = f.resonanceMotion.get();
            t.levelMotion = f.levelMotion.get();
        }

        s.inputDb = input.get();
        s.outputDb = output.get();
        s.color = (filter::Color) juce::roundToInt (color.get());
        s.blend = blend.get() / 100.0;
        s.motion.source = (motion::Source) juce::roundToInt (motion.get());
        s.motion.wave = (motion::Wave) juce::roundToInt (wave.get());
        s.motion.swing = swing.get() / 100.0;
        s.motion.glide = glide.get() / 100.0;
        s.motion.threshDb = threshold.get();
        s.motion.sensitivityDb = sensitivity.get();
        s.motion.attackMs = attack.get();
        s.motion.decayMs = decay.get();
        s.motion.sustain = sustain.get() / 100.0;
        s.motion.releaseMs = release.get();
        processor.setSettings (s);

        std::array<float*, 8> ptrs {};
        const int n = juce::jmin (chans, (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), n, fc.bufferNumSamples, positionFor (fc));
    }

    void TwinProwlPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerTwinProwlPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<TwinProwlPlugin>();
    }
}
