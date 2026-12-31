#pragma once

#include "Dawd.h"

// ARA 2: an audio editor such as Acoustica or Melodyne works on the audio of
// one clip (op setClipAra, ops/Ara.cpp). The engine hosts it (ARAFileReader,
// one ARA document per plugin and edit); the plugin reads the source file
// itself and renders the clip in place of the engine, live and in every
// render. Its edits are an archive in the edit file (ARADOCUMENT).
//
// The plugin has an address like a module: "a<N>", N = the id of its clip.
// The op pluginWindow opens and closes its editor with it, and closing after
// an edit books a process action with undo (PluginWindows.cpp).
//
// ARA needs the plugin's component in this process: the instance of a clip
// does not run in the sandbox (engine patch tracktion-ara-instance-in-process).
namespace dawd
{
    // Is an ARA editor set on the clip? (also when its plugin is missing)
    bool hasAra (const te::AudioClipBase&);

    // Why the editor of the clip cannot play ("" = it works or there is none)
    juce::String araProblem (te::AudioClipBase&);

    // Error text for ops that change the audio under an ARA editor ("" = no editor)
    juce::String araClipError (const te::AudioClipBase&);

    juce::String araPluginId (const te::AudioClipBase&);   // "a<N>"
    te::AudioClipBase* findAraClip (te::Edit&, const juce::String& id);
    te::Plugin* findAraPlugin (te::Edit&, const juce::String& id);   // nullptr = none or not loaded
    juce::StringArray araPluginIds (te::Edit&);

    // Field for state: {id, plugin, vendor, window | problem} (void without editor)
    juce::var clipAraOf (te::AudioClipBase&);

    // The edits of one clip as an archive, and back into the clip
    juce::MemoryBlock araArchive (te::AudioClipBase&);
    void restoreAraArchive (te::AudioClipBase&, const juce::MemoryBlock&);

    // Before a copy of the clip (split, duplicate): the edits go into its
    // state, so the copy brings them along
    void keepAraEditsForCopy (te::Clip&);

    // Set the editor. Error text or "" (then the clip plays through it)
    juce::String setAra (te::AudioClipBase&, const juce::PluginDescription&);
    void clearAra (te::AudioClipBase&);
}
