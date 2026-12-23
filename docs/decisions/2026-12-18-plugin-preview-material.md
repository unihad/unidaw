# What a plugin preview plays

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-18

## Context

The global search finds plugins (Ctrl+K, "⌕ Search plugins…" in every
plugin list), but a hit could only be added, not heard first. Open was what
a preview should play: an instrument needs notes, an effect needs audio.

## Decision

A plugin preview renders the plugin alone in a throwaway edit — the song
is not touched (op `previewPlugin`, read-only, no node action, no undo
step). What it plays depends on the class of the plugin:

- **Instrument**: a fixed phrase of a few notes — two chords and a rising
  line in C major, 4 s at 120 BPM. If the instrument stays silent with
  it (a drum sampler without sounds on those keys), a drum pattern in GM
  layout. Normalised to -1 dBFS peak: the level of an instrument says
  little about its sound.
- **MIDI effect**: the same phrase through the effect into a 4OSC.
- **Audio effect**: the selected track from the playhead (4 s, without the
  master chain), so the effect is heard on the material it is meant for.
  Without a selected track, or where the track is silent there, a built-in
  example — 4OSC chords and the Drum Kit. Dry and wet keep the same gain
  and are only lowered, so the level change of the effect stays audible.

In the Flow UI ▶ next to a plugin hit and Shift+Enter play the preview;
Enter still adds the plugin.

## Consequences

- Presets of a module have no preview yet; they load into the module and
  play with the song.
- The preview needs an open song (the plugin is resolved in its edit).
