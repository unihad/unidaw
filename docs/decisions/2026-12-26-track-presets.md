# Track presets: a whole track, copied into every song

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-26

## Context

`savePreset` keeps one plugin, a recipe keeps chains without their clips. To
use a finished track in the next song — sound, fader moves, notes, takes — it
had to be built again.

## Decision

- A track preset holds the **whole track**: plugins with state and wiring,
  fader, automation, clips and takes. Saving or loading without the clips is a
  switch, not a second kind of preset.
- It is **global** (config folder) and **independent**: audio of the project
  is copied into the preset and from there into the target project. Neither
  the old song nor the preset is needed after loading. Audio outside the
  project (sample libraries) keeps its path and is not copied.
- What **belongs to the song stays there**: shared reverbs, groups and
  sidechains do not come along; the reply and the status line name them. An
  instrument shared with another track does come along, as a copy, because the
  track would be silent without it.
- The material starts at a **section** of the target song and follows its
  tempo. Audio that does not follow a tempo keeps its speed, with a warning,
  instead of being stretched without asking.
- Loading is **one undo step** and leaves nothing behind when it fails.
- The chain uses the op steps of the recipes, not a second format.

## Consequences

- A preset does not follow later changes of the track; saving under the same
  name replaces it.
- Loading takes about a second per plugin, as with recipes (`loadPreset`
  waits until the plugin has its values).
- The level of a send into a shared reverb is lost; it has to be set again.
- Test: `track_preset_flow`.
