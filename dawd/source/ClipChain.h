#pragma once

#include "Dawd.h"

// Live chain per clip (2026-12-05): audio effects directly at an audio clip,
// in the engine's plugin list of the clip (AudioClipBase::getPluginList).
// They play live with the clip, before its fades and before the chain of
// its track, and are in every render. Unlike modules they have no place in
// the routing matrix: one clip, one chain, no sends, no wet knob.
//
//   id      "c<N>" (property dawdClipFx on the plugin, unique in the edit;
//           copies from splitClip/duplicateClip get a new number)
//   label   optional name, an address like the id (as with modules)
//
// setParameter/listParameters take the id like a module id, automation
// targets are "c<N>.<parameter name>" in song time. The curve belongs to the
// material: it moves with the clip (moveClip, duplicateClip, section ops)
// — the anchor dawdFxAnchor on the clip remembers the song second of the
// source start, syncClipChains shifts the curves when it changes.
// External plugins run in the sandbox like modules (the engine creates
// every plugin instance through the same formats).
// The chain sounds only while the clip plays: a reverb tail ends at the clip
// end (the engine processes a clip only in its range).
namespace dawd
{
    bool isClipPlugin (const te::Plugin&);

    // Plugin by id ("c3") or label; clip: the clip it sits on
    te::Plugin* findClipPlugin (te::Edit&, const juce::String& idOrLabel, te::AudioClipBase** clip = nullptr);
    juce::String clipPluginId (const te::Plugin&);   // "c3" or ""
    juce::String clipPluginLabel (const te::Plugin&);
    juce::StringArray clipPluginIds (te::Edit&);

    // Field for state: [{id, name, label?, sandbox?, hosting?}] in chain order
    // (void without chain)
    juce::var clipChainOf (te::AudioClipBase&);

    // Insert a plugin state at index (-1 = end) into the clip's chain; new id.
    // Error text or "" (id: the new id)
    juce::String insertClipPlugin (te::Edit&, te::AudioClipBase&, const juce::ValueTree& pluginState, int index,
                                   const juce::String& label, juce::String& id);

    // Error text or "" for a label (empty = fine)
    juce::String checkClipPluginLabel (te::Edit&, const juce::String& label);

    // After every mutating op and on load: unique ids, curves follow their
    // clip. True if anything changed (the caller saves).
    bool syncClipChains (te::Edit&);
}
