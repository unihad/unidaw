#pragma once

#include "Dawd.h"

#include <array>
#include <atomic>
#include <map>
#include <memory>

// External MIDI (built-in instrument "External MIDI"): a MIDI track plays a
// device outside unidaw. The module sends the notes and controllers of its
// track to a MIDI port, in time with the audio, and is silent itself.
//
// Notes with expression (bend/pressure/slide) arrive from the clip as MPE
// (channels 2-16, one per note). A MIDI 2.0 port gets them as per-note
// messages on one channel; a MIDI 1.0 port gets the MPE stream itself.
//
// Controller names (CC number -> name on the device) are part of the module,
// so they travel with the song, presets and recipes; setControllers and the
// controller lane use them. ARCHITECTURE.md, External MIDI.
namespace dawd
{
    struct DawdContext;
    class ExternalMidiStream;   // events of one module on their way to its port

    class ExternalMidiPlugin : public te::Plugin
    {
    public:
        explicit ExternalMidiPlugin (te::PluginCreationInfo);
        ~ExternalMidiPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                { return "External MIDI"; }
        juce::String getPluginType() override                { return xmlTypeName; }
        juce::String getSelectableDescription() override     { return getName(); }
        bool isSynth() override                              { return true; }
        bool takesMidiInput() override                       { return true; }
        bool takesAudioInput() override                      { return false; }
        bool producesAudioWhenNoAudioInput() override        { return true; }
        int getNumOutputChannelsGivenInputs (int) override   { return 2; }
        BusLayout getBusses() const override                 { return BusLayout::singleStereoInOut(); }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override;
        void applyToBuffer (const te::PluginRenderContext&) override;
        void restorePluginStateFromValueTree (const juce::ValueTree&) override;

        // Settings (pluginSettings); "" = no port
        juce::String port() const;
        int channel() const;                    // 1..16
        juce::String protocol() const;          // auto | MIDI 1.0 | MIDI 2.0
        int delayMs() const;
        bool playsMidi2() const;                // the port is there and gets MIDI 2.0
        void setPort (const juce::String&);
        void setChannel (int);
        void setProtocol (const juce::String&);
        void setDelayMs (int);

        // CC number -> name on the device
        std::map<int, juce::String> controllerNames() const;
        void setControllerNames (const std::map<int, juce::String>&);

        // {port, connected, protocol (the one in use), channel, controllers?}
        juce::var status() const;

    private:
        void load();
        void convert (const juce::MidiMessage&, double due);
        void send (uint32_t word, double due);
        void send (uint32_t word1, uint32_t word2, double due);

        std::shared_ptr<ExternalMidiStream> stream;
        std::atomic<int> outChannel { 0 };      // 0..15
        std::atomic<double> delay { 0.0 };      // ms

        // Audio thread
        struct Member { int bend = 8192, pressure = 0, slide = 64, note = -1; };
        std::array<Member, 16> members;         // expression per MPE channel
        juce::universal_midi_packets::Midi1ToMidi2DefaultTranslator translator;
        double sampleRate = 44100.0, clock = 0.0;   // clock: when the next block is due (ms)
        bool expressionReady = false;           // bend range / MPE zone sent since the last stop
    };

    void registerExternalMidiPlugin (te::Engine&);
    void externalMidiStartup (DawdContext&);    // which ports may be used (test instance)
    void externalMidiShutdown();                // after the last edit: silence, close the ports

    juce::StringArray externalMidiPorts();      // names of the ports a module can play
    int externalMidiPortSeq();                  // counts the changes of that list (looked at every 2 s)

    // For position: {module id: {port, protocol}}, protocol "" = the port is not
    // there; void without such a module. A device that goes or comes back changes no version
    juce::var externalMidiConnections (te::Edit&);

    // The External MIDI module that a track plays (first of its layers) or nullptr
    ExternalMidiPlugin* externalMidiOf (te::Edit&, te::AudioTrack&, juce::String* moduleId = nullptr);

    // "" or the hint that these modules are not in a rendered file
    juce::String externalMidiRenderNote (te::Edit&);
}
