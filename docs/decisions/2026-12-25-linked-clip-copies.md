# Linked clip copies share the content, not the place

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-25

## Context

A repeated part (a bass riff, a drum bar) was copied with `duplicateClip`,
and every later change had to be made in each copy. `copies: true` writes
notes and controllers into all copies on demand, but only for MIDI and only
if the caller remembers it. What was missing: copies that stay the same by
themselves.

## Decision

- A clip can be repeated as a **linked copy** (`duplicateClip
  {alias: true}`; Flow UI: link button in the clip bar, Ctrl+Shift+D,
  "Copy is linked" in the ± popover). Audio and MIDI. The plain copy stays
  independent and stays the default.
- **Shared** is what the MIDI editor and the Audio editor change: notes,
  controllers, quantize, transpose, level; gain, fades, reverse, stretch,
  loop, warp, clip FX, pitch correction. A change to any linked clip changes
  all of them, in one undo step. There is no "original".
- **Own** is the place of each clip in the song: start, trimmed edges, name,
  mute, crossfade with its neighbour. A clip trimmed differently keeps
  showing its part of the changed content. If a change makes the clip longer
  or shorter, linked clips that showed the same part follow, but never into
  the next clip of their lane.
- A whole copy of a linked clip is linked too (also with
  `duplicateSection`), `alias: false` makes it independent.
- `setClip {alias: false}` unlinks one clip; it keeps sounding as it does. A
  cut (`splitClip`, a section op across the clip, a comp) unlinks the
  pieces, because a piece no longer has the whole content.
- **Not shared**: live plugins at a clip (each clip keeps its own chain,
  with its own ids and automation) and ARA editors (their edits belong to
  one clip: a linked clip takes none, a clip with one gets no linked copy).
- `processClip` renders exactly what one clip shows. If a linked clip shows
  another part or length, it refuses and names that clip.

## Consequences

- Each clip still holds its full content in the edit file; the link is an id
  on the clips (`dawdAlias`), and every op that changes content writes it to
  the others. Older projects are unchanged.
- `copies: true` and the pattern name stay as they are for independent
  copies.
- A new op that changes what sounds in a clip must use `AliasEdit`
  (`dawd/source/ClipAlias.h`).
- Test: `clip_alias_flow`.
