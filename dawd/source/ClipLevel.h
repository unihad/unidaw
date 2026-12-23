#pragma once

#include "Dawd.h"

// Level per MIDI clip (setClip gainDb on a MIDI clip). Like the gain of an
// audio clip it sits before the chain: a plugin right behind the instrument
// of the track scales the audio, not the velocities. The level of a clip
// holds from its start until the next clip of the track starts, so release
// and tails keep the level of their clip; a short ramp before each clip
// start avoids clicks. The values live on the clips (clip property
// dawdLevelDb); syncClipLevels puts the plugin where it belongs after each
// change — none without a level, none at an instrument that plays other
// tracks too (the level would change them as well).
namespace dawd
{
    class ClipLevelPlugin : public te::Plugin
    {
    public:
        explicit ClipLevelPlugin (te::PluginCreationInfo);
        ~ClipLevelPlugin() override;

        static const char* xmlTypeName;

        struct Step { double start; float gain; };   // from start (s) on: gain, until the next step

        juce::String getName() const override                        { return "Clip Level"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return numInputs; }
        BusLayout getBusses() const override                         { return BusLayout::singlePassThrough(); }
        bool takesMidiInput() override                               { return true; }
        bool canBeAddedToClip() override                             { return false; }
        bool canBeAddedToRack() override                             { return false; }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override {}
        void applyToBuffer (const te::PluginRenderContext&) override;

        void setSteps (std::vector<Step>);
        float gainAt (double seconds) const;   // message thread too (tests via the steps)

    private:
        juce::SpinLock lock;
        std::shared_ptr<const std::vector<Step>> steps;
        double sampleRate = 44100.0;
    };

    void registerClipLevelPlugin (te::Engine&);

    // Level of a MIDI clip in dB: the own value, else the velocity scaling
    // of an older project (MidiClip volume)
    double midiClipLevelDb (te::MidiClip&);
    void setMidiClipLevelDb (te::MidiClip&, double db);

    // "" or the reason a level cannot apply on this track (shared instrument)
    juce::String clipLevelBlocker (te::Edit&, te::AudioTrack& track);

    // Plugin behind the instrument of every MIDI track with a clip level,
    // steps from its clips; stale ones go. After every change of the edit.
    void syncClipLevels (te::Edit&);
}
