# Overlapping clip is an error, new lane only on request

- **Status:** accepted — implemented in branch `clip-fallen`
- **Date:** 2026-10-29
- **Partly superseded by:** [2026-12-30](2026-12-30-insert-goes-next-to-the-clips-that-play.md)
  (the insert in the Flow UI)
- **Supersedes:** from `decision.2026-10-12-*` (older decision,
  recording/insert conventions) the rule "every insert becomes its own
  lane" for `addClip`. Recordings stay one lane per take.

## Context

`addClip` created a new lane on every call and muted the lane that was
playing so far — without a message. `addMidiClip` did so on overlap, with
a warning on the side. In field test 2 (remix-1) the FX track was silent
this way: a second sample, no overlap. In field test 3 (stil-1) it was
the whole bass line: a new outro clip overlapped the old one, which was
not deleted yet.

## Decision (option A)

- If a clip (`addClip`, `addMidiClip`) overlaps a clip of the target
  lane, that is an error that names the clip: "overlaps 'Bass Outro'
  (71.1-84.4 s) on Bass.1 — delete/trim it first, or newLane: true …".
  Nothing is created.
- A new lane only exists for the first clip of a track, with
  `newLane: true` (a take) or for a different type (MIDI file on an
  audio lane and vice versa). The answer names the lanes that were muted
  in the process (`mutedLanes`, `warning`).
- `addClip`, like `addMidiClip`, goes into the playing lane (or the lane
  named as `track`) if there is room — two samples on one track both
  sound.
- The Flow UI passes `newLane: true` on insert: an insert there is a take
  for comping.

## Consequences

- Agents that replace a clip first delete or shorten the old one (the
  error says so).
- Tests that expect several inserts on one track as takes pass
  `newLane: true`.
- Details: `ARCHITECTURE.md`, recording/insert conventions; MCP docs on
  `addClip`/`addMidiClip`.
