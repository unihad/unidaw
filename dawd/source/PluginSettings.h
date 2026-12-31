#pragma once

#include "Dawd.h"

#include <functional>

// Make parameters readable and settable for agents: unique names (4OSC
// has e.g. "Mix" three times — Reverb, Delay, Chorus), values in real
// units (Hz, dB) next to the normalized 0..1, and settings that are not
// automatable parameters (4OSC: waveform, filter type, effects
// on/off) — without them 4OSC sounds like a sine and filters/effects do not work.
namespace dawd
{
    // Unique name of a parameter in the plugin: its own name, for
    // duplicates from the parameter id ("reverbMix" -> "Reverb Mix")
    juce::String parameterLabel (te::Plugin&, te::AutomatableParameter&);
    // All names in one pass (same rule as parameterLabel, in the
    // order of getAutomatableParameters) — parameterLabel per
    // parameter runs over all, for Surge XT (778) that became cubic
    juce::StringArray parameterLabels (te::Plugin&);

    // Parameter by unique name, else own name, else id
    te::AutomatableParameter* findParameter (te::Plugin&, const juce::String& name);

    // Remember the current names of all parameters: findParameter finds them
    // even after the next reload, as long as the plugin still reports
    // raw names there (auto node in the same op, settleParameterNames)
    void rememberParameterNames (te::Plugin&);

    // Find the normalized value (0..1) for a display text ("1.2 kHz", "-6 dB",
    // "Saw"): numbers by binary search over the plugin's text (k/m before the
    // unit included), words by sampling. Error text or "".
    juce::String valueForText (te::AutomatableParameter&, const juce::String& text, float& normalised);
    juce::String valueForNumberText (te::AutomatableParameter&, const juce::String& text, float& normalised, bool scaleMilli);

    // "real" = number in the displayed unit (dB, Hz, ms, %): if the
    // parameter's value range matches it (EQ, Limiter), directly, else
    // via the display text (compressor, external plugins); times whose text
    // switches between ms and s, always in ms. Error text (with unit) or "".
    bool realIsDisplay (te::AutomatableParameter&);
    juce::String valueForReal (te::AutomatableParameter&, double real, float& normalised);

    // Curve of a parameter over 0..1 without changing it: texts at n
    // sample points [[0..1, text], …], scale linear | log | stepped | choice
    // (choice: options), default = value when the plugin was loaded
    juce::var parameterShape (te::AutomatableParameter&, int samples);

    // Current value as the plugin shows it; real/min/max void where it shows
    // words. Asks the plugin for about ten texts
    struct ShownValue { juce::var real, min, max; juce::String unit, text; };
    ShownValue shownValue (te::AutomatableParameter&);

    // {index, name, value (0..1), real, text, unit, min, max}
    juce::var parameterVar (te::Plugin&, te::AutomatableParameter&, int index);

    struct PluginSetting
    {
        juce::String name;
        juce::String kind;               // choice | int | bool | float
        juce::StringArray options;       // choice
        int min = 0, max = 1;            // int
        double fmin = 0.0, fmax = 1.0;   // float
        juce::String unit;               // float/int: unit ("ms", "Hz")
        std::function<juce::var()> get;
        std::function<void (const juce::var&)> set;
    };

    // Settings of a plugin without automation parameters: 4OSC (waves,
    // filter, effects), Chorus and Phaser (all controls), Delay (length),
    // External MIDI, "Reads MPE" of a VST3/LV2 instrument — empty for others
    std::vector<PluginSetting> pluginSettings (te::Plugin&);

    // Does this instrument read MPE, so that each note may come on a channel of
    // its own? The built-in ones know it; for VST3, LV2 and a device at a
    // MIDI 1.0 port the user says it (setting "Reads MPE")
    bool readsMpe (te::Plugin&);
    inline const juce::Identifier readsMpeProperty { "dawdReadsMpe" };   // state of the module, only when on

    // Check the value and bring it into the form of the setting; error text or ""
    juce::String checkSetting (const PluginSetting&, const juce::var& in, juce::var& out);

    // {name, kind, value, options | min/max}
    juce::var settingVar (const PluginSetting&);
}
