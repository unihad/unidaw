#pragma once

#include "Dawd.h"

// Presets for agents (and humans): find and load the sounds a plugin
// brings — without plugin GUI. Sources:
// - dawd: states saved with savePreset (<config>/presets/<Plugin>/),
//   for every plugin, also the built-in ones (4OSC, Sampler)
// - program: programs of the plugin (LV2 presets, VST3 program lists)
// - file: preset files of known plugins — Surge XT (.fxp in the
//   patch folders), VST3 (.vstpreset under ~/.vst3/presets/<Vendor>/<Plugin>),
//   Dexed (DX7 cartridges .syx: one entry per voice, program = voice)
namespace dawd
{
    struct PresetEntry
    {
        juce::String name, category, source;   // source: dawd | program | file
        juce::File file;                        // dawd, file
        int program = -1;                       // program; file: voice of a DX7 cartridge
        juce::String catalogPath;               // file from a catalog, relative: look for the file only when loading
    };

    std::vector<PresetEntry> presetsFor (DawdContext&, te::Plugin&);

    // Path from a preset catalog (plugin-profiles/*-presets.json,
    // *-sounds.json): relative to the plugin's preset folder (Surge XT:
    // patches_factory/..., Dexed: Cartridges/..., sfizz: <folder>/x.sfz),
    // older catalogs absolute. Does f match? Relative = f ends with "/" + path.
    bool matchesCatalogPath (const juce::File& f, const juce::String& path);

    // Loads the entry; error text or "". changed = number of parameters
    // whose value changed in the process (shows that the sound changed)
    // stateChanged (optional): the plugin state has changed, even
    // if no parameter reports it yet (Surge XT after the first render)
    juce::String loadPresetEntry (DawdContext&, te::Plugin&, const PresetEntry&, int& changed, bool* stateChanged = nullptr);

    // An explored sound (sound catalog: base preset + params) describes the
    // fresh plugin with these on top. A preset may leave some knobs alone
    // (Dexed: Cutoff, OP switches ...): puts those back to their start value,
    // except the ones params sets. Call after loadPresetEntry; returns the
    // number of knobs that moved
    int resetKnobsOutsidePreset (te::Plugin&, const juce::var& params);

    // Save state as a dawd preset; error text or "", file = file
    juce::String savePresetFile (DawdContext&, te::Plugin&, const juce::String& name,
                                 const juce::String& category, juce::File& file);

    // State as a dawd preset into exactly this file (recipes: state/<ref>.dawdpreset)
    juce::String writePresetFile (te::Plugin&, const juce::String& name, const juce::File& file);

    // File that a plugin loads (sfizz: .sfz) — replace it in the plugin state.
    // Error text or ""; kind = what the file is ("sfz")
    juce::String setPluginFile (te::Plugin&, const juce::File& file, juce::String& kind);

    // Folder of a plugin's dawd presets
    juce::File dawdPresetDir (DawdContext&, te::Plugin&);
}
