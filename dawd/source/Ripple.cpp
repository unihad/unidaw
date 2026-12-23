#include "Ripple.h"

namespace dawd
{
    const char* RipplePlugin::xmlTypeName = "dawdRipple";

    namespace
    {
        struct RateChoice { const char* name; double stepsPerQuarter; };

        // One pulse per note value (D = dotted, T = triplet); 0 = Free (Speed in Hz)
        constexpr std::array<RateChoice, 15> rates { {
            { "1/1", 0.25 }, { "1/2D", 1.0 / 3.0 }, { "1/2", 0.5 }, { "1/2T", 0.75 }, { "1/4D", 2.0 / 3.0 }, { "1/4", 1.0 }, { "1/4T", 1.5 },
            { "1/8D", 4.0 / 3.0 }, { "1/8", 2.0 }, { "1/8T", 3.0 }, { "1/16D", 8.0 / 3.0 }, { "1/16", 4.0 }, { "1/16T", 6.0 }, { "1/32", 8.0 }, { "Free", 0.0 } } };
        constexpr int defaultRate = 8;

        // Names of the shapes in Tuning::shapes (RippleDsp.h), same order
        juce::StringArray shapeNames()
        {
            return { "Classic", "Sine", "Triangle", "Ramp Up", "Ramp Down", "Saw Up", "Saw Down", "Square", "Round Square", "Trapezoid", "Short Pulse" };
        }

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

    RipplePlugin::RipplePlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto* um = getUndoManager();
        rate.referTo (state, "rate", um, (float) defaultRate);
        speed.referTo (state, "speed", um, 4.0f);
        shape.referTo (state, "shape", um, 0.0f);
        depth.referTo (state, "depth", um, 50.0f);
        swing.referTo (state, "swing", um, 0.0f);
        accent.referTo (state, "accent", um, 0.0f);
        spread.referTo (state, "spread", um, 0.0f);
        shift.referTo (state, "shift", um, 0.0f);
        rateFollow.referTo (state, "rateFollow", um, 0.0f);
        depthFollow.referTo (state, "depthFollow", um, 0.0f);
        threshold.referTo (state, "threshold", um, -40.0f);
        rise.referTo (state, "rise", um, 500.0f);
        fall.referTo (state, "fall", um, 500.0f);
        detector.referTo (state, "detector", um, 0.0f);
        level.referTo (state, "level", um, 0.0f);

        const juce::StringArray detectors { "Level", "Gate" };
        rateParam = addParam ("rate", "Rate", { 0.0f, (float) rates.size() - 1.0f, 1.0f }, choiceText (rateNames()), choiceValue (rateNames()));
        speedParam = addParam ("speed", "Speed", logRange (0.1f, 20.0f), number (2, " Hz"), nullptr);
        shapeParam = addParam ("shape", "Shape", { 0.0f, (float) shapeNames().size() - 1.0f, 1.0f }, choiceText (shapeNames()), choiceValue (shapeNames()));
        depthParam = addParam ("depth", "Depth", { 0.0f, 100.0f }, number (0, " %"), nullptr);
        swingParam = addParam ("swing", "Swing", { -100.0f, 100.0f }, number (0, " %"), nullptr);
        accentParam = addParam ("accent", "Accent", { -20.0f, 20.0f }, number (1, " dB"), nullptr);
        spreadParam = addParam ("spread", "Spread", { 0.0f, 100.0f }, number (0, " %"), nullptr);
        shiftParam = addParam ("shift", "Shift", { -50.0f, 50.0f }, number (0, " %"), nullptr);
        rateFollowParam = addParam ("rateFollow", "Rate Follow", { -6.0f, 6.0f }, number (2, " oct"), nullptr);
        depthFollowParam = addParam ("depthFollow", "Depth Follow", { -100.0f, 100.0f }, number (0, " %"), nullptr);
        thresholdParam = addParam ("threshold", "Threshold", { -80.0f, 0.0f }, number (1, " dB"), nullptr);
        riseParam = addParam ("rise", "Rise", logRange (0.1f, 5000.0f), milliseconds, nullptr);
        fallParam = addParam ("fall", "Fall", logRange (0.1f, 5000.0f), milliseconds, nullptr);
        detectorParam = addParam ("detector", "Detector", { 0.0f, 1.0f, 1.0f }, choiceText (detectors), choiceValue (detectors));
        levelParam = addParam ("level", "Level", { -48.0f, 48.0f }, number (1, " dB"), nullptr);

        rateParam->attachToCurrentValue (rate);
        speedParam->attachToCurrentValue (speed);
        shapeParam->attachToCurrentValue (shape);
        depthParam->attachToCurrentValue (depth);
        swingParam->attachToCurrentValue (swing);
        accentParam->attachToCurrentValue (accent);
        spreadParam->attachToCurrentValue (spread);
        shiftParam->attachToCurrentValue (shift);
        rateFollowParam->attachToCurrentValue (rateFollow);
        depthFollowParam->attachToCurrentValue (depthFollow);
        thresholdParam->attachToCurrentValue (threshold);
        riseParam->attachToCurrentValue (rise);
        fallParam->attachToCurrentValue (fall);
        detectorParam->attachToCurrentValue (detector);
        levelParam->attachToCurrentValue (level);
    }

    RipplePlugin::~RipplePlugin()
    {
        notifyListenersOfDeletion();

        for (auto& p : allParams())
            p->detachFromCurrentValue();
    }

    std::vector<te::AutomatableParameter::Ptr> RipplePlugin::allParams() const
    {
        return { rateParam, speedParam, shapeParam, depthParam, swingParam, accentParam, spreadParam, shiftParam,
                 rateFollowParam, depthFollowParam, thresholdParam, riseParam, fallParam, detectorParam, levelParam };
    }

    double RipplePlugin::getLatencySeconds()
    {
        return ripple::Processor::latencySamples (sampleRate) / sampleRate;
    }

    void RipplePlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        channels = 0;
        freeNext = -1.0;
        songPosition = std::make_unique<te::tempo::Sequence::Position> (te::createPosition (edit.tempoSequence));
    }

    void RipplePlugin::deinitialise()
    {
        songPosition.reset();
    }

    void RipplePlugin::reset()
    {
        processor.reset();
        freeNext = -1.0;
    }

    // Place of the block in the pattern (pulses since the song start) and
    // its speed. Note values follow tempo changes and ramps. Free counts on
    // from block to block, so a moving Speed does not jump; start and seek
    // take song time * Speed.
    ripple::Position RipplePlugin::positionFor (const te::PluginRenderContext& fc)
    {
        // the engine gives the time of the output: the audio coming in is ahead by our own latency
        const double start = fc.editTime.getStart().inSeconds() + getLatencySeconds(), seconds = fc.bufferNumSamples / sampleRate;
        const auto& choice = rates[(size_t) juce::jlimit (0, (int) rates.size() - 1, juce::roundToInt (rateParam->getCurrentValue()))];
        ripple::Position pos;
        pos.running = fc.isPlaying;

        if (choice.stepsPerQuarter <= 0.0 || songPosition == nullptr)
        {
            const double hz = speedParam->getCurrentValue();

            if (std::abs (start - freeNext) > 1.0e-3)
                freeSteps = start * hz;

            pos.steps = freeSteps;
            pos.stepsPerSecond = hz;
            freeSteps += hz * seconds;
            freeNext = start + seconds;
            return pos;
        }

        freeNext = -1.0;
        songPosition->set (te::TimePosition::fromSeconds (start));
        const double from = songPosition->getPPQTime();
        songPosition->set (te::TimePosition::fromSeconds (start + seconds));
        pos.steps = from * choice.stepsPerQuarter;
        pos.stepsPerSecond = (songPosition->getPPQTime() - from) / seconds * choice.stepsPerQuarter;
        return pos;
    }

    void RipplePlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        const int chans = fc.destBuffer->getNumChannels();

        if (chans != channels)
        {
            processor.prepare (sampleRate, chans);
            channels = chans;
        }

        // Parameters instead of CachedValue: follow the automation
        ripple::Settings s;
        s.depth = depthParam->getCurrentValue() / 100.0;
        s.swing = swingParam->getCurrentValue() / 100.0;
        s.accentDb = accentParam->getCurrentValue();
        s.spread = spreadParam->getCurrentValue() / 100.0;
        s.shift = shiftParam->getCurrentValue() / 100.0;
        s.rateFollow = rateFollowParam->getCurrentValue();
        s.depthFollow = depthFollowParam->getCurrentValue() / 100.0;
        s.threshDb = thresholdParam->getCurrentValue();
        s.riseMs = riseParam->getCurrentValue();
        s.fallMs = fallParam->getCurrentValue();
        s.gate = detectorParam->getCurrentValue() >= 0.5f;
        s.levelDb = levelParam->getCurrentValue();
        s.shape = juce::roundToInt (shapeParam->getCurrentValue());
        processor.setSettings (s);

        std::array<float*, 8> ptrs {};
        const int n = juce::jmin (chans, (int) ptrs.size());

        for (int c = 0; c < n; ++c)
            ptrs[(size_t) c] = fc.destBuffer->getWritePointer (c, fc.bufferStartSample);

        processor.process (ptrs.data(), n, fc.bufferNumSamples, positionFor (fc));
    }

    void RipplePlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        te::copyPropertiesToCachedValues (v, rate, speed, shape, depth, swing, accent, spread, shift, rateFollow, depthFollow, threshold, rise, fall, detector, level);

        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto& p : allParams())
            p->updateFromAttachedValue();
    }

    void registerRipplePlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<RipplePlugin>();
    }
}
