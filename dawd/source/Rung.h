#pragma once

#include "Dawd.h"
#include "RungDsp.h"

// Rung (built-in instrument "Rung"): three oscillators whose Wave knob sweeps
// from ramp over triangle, saw and square to a thin pulse, plus noise, into a
// four-pole ladder low pass with resonance up to self-oscillation (Peak).
// Two envelopes: Amp for the level, Sweep for the cutoff. Eight voices,
// sustain pedal, pitch bend over two semitones. Wander detunes the voices
// against each other and lets them drift slowly. The signal path is in
// RungDsp.h.
namespace dawd
{
    class RungPlugin : public te::Plugin
    {
    public:
        explicit RungPlugin (te::PluginCreationInfo);
        ~RungPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Rung"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int) override           { return 2; }
        BusLayout getBusses() const override                         { return BusLayout::singleStereoInOut(); }
        bool takesMidiInput() override                               { return true; }
        bool isSynth() override                                      { return true; }
        bool producesAudioWhenNoAudioInput() override                { return true; }
        double getTailLength() const override;

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override {}
        void reset() override;
        void midiPanic() override                                    { reset(); }
        void applyToBuffer (const te::PluginRenderContext&) override;
        void restorePluginStateFromValueTree (const juce::ValueTree&) override;

    private:
        // One knob: value in the state and its parameter
        struct Knob
        {
            juce::CachedValue<float> value;
            te::AutomatableParameter::Ptr param;

            float get() const { return param->getCurrentValue(); }   // follows the automation
        };

        struct OscKnobs { Knob wave, pitch, mix; };

        std::array<OscKnobs, 3> osc;
        Knob noise, wander, cutoff, peak, keys, sweep;
        Knob ampAttack, ampDecay, ampSustain, ampRelease, sweepAttack, sweepDecay, sweepSustain, sweepRelease;
        Knob velocity, output;
        std::vector<Knob*> knobs;   // all of them, filled by the constructor

        rung::Settings current() const;
        void handle (const juce::MidiMessage&);
        rung::Synth synth;
    };

    void registerRungPlugin (te::Engine&);
}
