#include "Rung.h"

namespace dawd
{
    const char* RungPlugin::xmlTypeName = "dawdRung";

    namespace
    {
        using Text = std::function<juce::String (float)>;

        Text unit (const char* name, int decimals)
        {
            return [name, decimals] (float v) { return juce::String (v, decimals) + " " + name; };
        }

        juce::NormalisableRange<float> skewed (float low, float high, float middle)
        {
            juce::NormalisableRange<float> r (low, high);
            r.setSkewForCentre (middle);
            return r;
        }
    }

    RungPlugin::RungPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto add = [this] (Knob& k, const juce::String& id, const juce::String& name, float start,
                           juce::NormalisableRange<float> range, Text text) {
            k.value.referTo (state, id, getUndoManager(), start);
            k.param = addParam (id, name, range, text, nullptr);
            k.param->attachToCurrentValue (k.value);
            knobs.push_back (&k);
        };

        const juce::NormalisableRange<float> percent (0.0f, 100.0f), time = skewed (0.5f, 10000.0f, 300.0f);

        for (size_t i = 0; i < osc.size(); ++i)
        {
            const juce::String n ((int) i + 1);
            add (osc[i].wave, "wave" + n, "Wave " + n, 50.0f, percent, unit ("%", 1));
            add (osc[i].pitch, "pitch" + n, "Pitch " + n, 0.0f, { -36.0f, 36.0f }, unit ("st", 2));
            add (osc[i].mix, "mix" + n, "Mix " + n, i == 0 ? 100.0f : 0.0f, percent, unit ("%", 1));
        }

        add (noise, "noise", "Noise", 0.0f, percent, unit ("%", 1));
        add (wander, "wander", "Wander", 30.0f, percent, unit ("%", 1));
        add (cutoff, "cutoff", "Cutoff", 2000.0f, skewed (20.0f, 24000.0f, 700.0f), unit ("Hz", 1));
        add (peak, "peak", "Peak", 0.0f, percent, unit ("%", 1));
        add (keys, "keys", "Cutoff Keys", 0.0f, percent, unit ("%", 1));
        add (sweep, "sweep", "Cutoff Sweep", 0.0f, { -96.0f, 96.0f }, unit ("st", 1));
        add (ampAttack, "ampAttack", "Amp Attack", 2.0f, time, unit ("ms", 1));
        add (ampDecay, "ampDecay", "Amp Decay", 400.0f, time, unit ("ms", 1));
        add (ampSustain, "ampSustain", "Amp Sustain", 80.0f, percent, unit ("%", 1));
        add (ampRelease, "ampRelease", "Amp Release", 150.0f, time, unit ("ms", 1));
        add (sweepAttack, "sweepAttack", "Sweep Attack", 2.0f, time, unit ("ms", 1));
        add (sweepDecay, "sweepDecay", "Sweep Decay", 400.0f, time, unit ("ms", 1));
        add (sweepSustain, "sweepSustain", "Sweep Sustain", 30.0f, percent, unit ("%", 1));
        add (sweepRelease, "sweepRelease", "Sweep Release", 150.0f, time, unit ("ms", 1));
        add (velocity, "velocity", "Velocity", 50.0f, percent, unit ("%", 1));
        add (output, "output", "Output", 0.0f, { -40.0f, 12.0f }, unit ("dB", 1));
    }

    RungPlugin::~RungPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs)
            k->param->detachFromCurrentValue();
    }

    double RungPlugin::getTailLength() const
    {
        return 2.5 * ampRelease.get() / 1000.0;   // the time is until 40 dB below
    }

    rung::Settings RungPlugin::current() const
    {
        rung::Settings s;

        for (size_t i = 0; i < osc.size(); ++i)
            s.osc[i] = { osc[i].wave.get() / 25.0, osc[i].pitch.get(), osc[i].mix.get() / 100.0 };

        s.noise = noise.get() / 100.0;
        s.wander = wander.get() / 100.0;
        s.cutoff = cutoff.get();
        s.peak = peak.get() / 100.0;
        s.keys = keys.get() / 100.0;
        s.sweep = sweep.get();
        s.amp = { ampAttack.get() / 1000.0, ampDecay.get() / 1000.0, ampSustain.get() / 100.0, ampRelease.get() / 1000.0 };
        s.sweepTimes = { sweepAttack.get() / 1000.0, sweepDecay.get() / 1000.0, sweepSustain.get() / 100.0, sweepRelease.get() / 1000.0 };
        s.velocity = velocity.get() / 100.0;
        s.output = juce::Decibels::decibelsToGain ((double) output.get());
        return s;
    }

    void RungPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        synth.setSettings (current());
        synth.prepare (info.sampleRate);
    }

    void RungPlugin::reset()
    {
        synth.silence();
    }

    void RungPlugin::handle (const juce::MidiMessage& m)
    {
        if (m.isNoteOn())
            synth.noteOn (m.getNoteNumber(), m.getFloatVelocity());
        else if (m.isNoteOff())
            synth.noteOff (m.getNoteNumber());
        else if (m.isPitchWheel())
            synth.setBend ((m.getPitchWheelValue() - 8192) / 8192.0 * 2.0);
        else if (m.isController() && m.getControllerNumber() == 64)
            synth.setPedal (m.getControllerValue() >= 64);
        else if (m.isAllNotesOff())
            synth.releaseAll();
        else if (m.isAllSoundOff())
            synth.silence();
    }

    void RungPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        synth.setSettings (current());

        if (fc.bufferForMidiMessages != nullptr && fc.bufferForMidiMessages->isAllNotesOff)
            synth.releaseAll();

        auto& buffer = *fc.destBuffer;
        auto* out = buffer.getWritePointer (0, fc.bufferStartSample);
        int at = 0;
        const auto renderTo = [&] (int end) {
            for (; at < end; ++at)
                out[at] = (float) synth.next();
        };

        if (fc.bufferForMidiMessages != nullptr)
            for (auto& m : *fc.bufferForMidiMessages)
            {
                renderTo (juce::jlimit (at, fc.bufferNumSamples - 1, juce::roundToInt (m.getTimeStamp() * sampleRate) - fc.bufferStartSample));
                handle (m);
            }

        renderTo (fc.bufferNumSamples);

        for (int c = 1; c < buffer.getNumChannels(); ++c)
        {
            if (c == 1)
                buffer.copyFrom (c, fc.bufferStartSample, buffer, 0, fc.bufferStartSample, fc.bufferNumSamples);
            else
                buffer.clear (c, fc.bufferStartSample, fc.bufferNumSamples);
        }
    }

    void RungPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs)
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerRungPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<RungPlugin>();
    }
}
