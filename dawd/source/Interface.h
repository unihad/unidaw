#pragma once

#include <juce_core/juce_core.h>

#include <map>
#include <memory>
#include <vector>

// Audio interface (RME Fireface UC): hardware monitoring matrix, faders,
// input and output controls via the ALSA mixer elements of the
// snd-usb-audio quirk (~/dev/fireface-uc). The controls do not belong to the
// edit — they are stored per project in interface.json (ops/Interface.cpp).
namespace dawd
{
    // A control (ALSA mixer element with one value)
    struct IfControl
    {
        juce::String name;
        bool isBool = false;
        int min = 0, max = 0, value = 0;
        std::shared_ptr<const std::vector<double>> db;   // dB per step (value - min), -inf = mute; null = without dB
    };

    // Level meters of the device (driver controls "Level Meter Peak"/"RMS"):
    // per channel linear 0..1 (1 = 0 dBFS) in the order inputs 1-18,
    // playback 1-18, outputs 1-18. The peak applies since the last
    // read (every reader resets it), the device smooths the RMS.
    struct IfMeters
    {
        static constexpr int perGroup = 18;
        static constexpr int channels = 3 * perGroup;
        std::vector<float> peak, rms;
    };

    // Channel names in driver order (as in the matrix control names)
    const juce::StringArray& interfaceInputNames();
    const juce::StringArray& interfaceOutputNames();

    // Access to the controls: real (ALSA) or simulated (test suite,
    // --interface-sim — no test touches the real device)
    struct InterfaceBackend
    {
        virtual ~InterfaceBackend() = default;
        virtual bool simulated() const = 0;

        // ID of the connected device — "" = not there; changes
        // on unplug/plug-in (USB device number)
        virtual juce::String token() = 0;
        virtual juce::String deviceName() = 0;
        virtual bool read (std::vector<IfControl>& out) = 0;

        // Write values (name -> step); "" = ok, else error text
        virtual juce::String write (const std::vector<std::pair<juce::String, int>>& values) = 0;

        // Level meters; false = no device or driver without level meters.
        // Reads only the two meter controls — cheap enough for ~15 queries/s
        virtual bool meters (IfMeters& out) = 0;

        // Simulation only: unplug / plug in the device (values as after
        // power-on); set the level of a channel (linear, stays put)
        virtual void simulatePresent (bool) {}
        virtual void simulateMeter (int /*channel*/, float /*peak*/, float /*rms*/) {}
    };

    std::unique_ptr<InterfaceBackend> makeAlsaInterface();
    std::unique_ptr<InterfaceBackend> makeSimInterface();

    // View of the controls: matrix (output x source), fader per output,
    // input controls, output levels. Outputs and sources come from the
    // control names ("<output> from <source> Playback Volume",
    // "<output> Mix Playback Volume").
    struct InterfaceModel
    {
        std::vector<IfControl> controls;
        std::map<juce::String, size_t> index;
        juce::StringArray outputs, sources;

        static InterfaceModel build (std::vector<IfControl> controls);

        const IfControl* find (const juce::String& name) const;

        static juce::String matrixName (const juce::String& out, const juce::String& src);
        static juce::String faderName (const juce::String& out);

        // Matrix crosspoint or fader — the monitor mix; levels and gains
        // belong to the device (knobs on the front), not to the song
        static bool isMixControl (const juce::String& name);
        juce::String outputLevelName (const juce::String& out) const;   // "" = no control

        // A channel or a pair ("Phones", "Line 1/2", "PCM 3/4") -> channels;
        // empty = unknown
        juce::StringArray resolve (const juce::String& name, bool output) const;
        juce::StringArray pairs (bool output) const;

        // Start state of the device: PCM n -> output n, PCM 1/2 also to the
        // headphones, inputs muted, faders 0 dB
        std::map<juce::String, int> defaultMix() const;

        static double toDb (const IfControl& c, int value);         // -inf = mute
        static int fromDb (const IfControl& c, double db);          // next step, never mute
        static int muteValue (const IfControl& c);                  // -1 = no mute step
    };
}
