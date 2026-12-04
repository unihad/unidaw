#pragma once

#include "Dawd.h"

// Knowledge about plugins for agents (dawd/plugin-profiles/): the core set
// (coreset.json — what listPlugins shows by default, with category and
// "what for"), measured profiles (<format>-<uid>.json, tools/
// profile_plugin.py) and curated short notes (notes/<format>-<uid>.md).
namespace dawd
{
    juce::File profilesDirectory();

    struct CoreEntry
    {
        juce::String name, format, category, purpose;
    };

    const std::vector<CoreEntry>& coreSet();
    const CoreEntry* coreEntryFor (const juce::String& name);

    // "<format>-<uid>" (builtin: "builtin-<type>")
    juce::String profileSlug (const juce::String& format, const juce::String& uid);

    // Measured profile (parsed JSON) or void; short note or ""
    juce::var loadProfile (const juce::String& slug);
    juce::String loadNotes (const juce::String& slug);
}
