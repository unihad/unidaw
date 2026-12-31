# Play on a controller starts at the clock

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-30

## Context

Play in the Flow UI starts [where the clock stands](2026-12-30-play-starts-where-the-clock-stands.md).
Play on Push 2, on a Mackie Control and over OSC still started at the loop
start or at 0. unidaw could not do better: the play cursor (click in the
ruler) was known only to the browser.

## Decision

- **Play on Push 2, Mackie Control and `/unidaw/play` start where Play in the
  Flow UI starts**: at the play cursor, else at the loop start, else where the
  playhead stands, at the song end at 0.
- **unidaw keeps the play cursor**, one per open project (op `playCursor`).
  The Flow UI sets it and takes it over when it changes elsewhere, so all
  windows show the same one and it survives a reload of the page. It is not
  part of the song: no version, no undo step, not saved.
- **The op `play` keeps its default**, the loop start or 0.

## Consequences

- `/unidaw/play` while the song plays starts again at the play cursor or the
  loop start; with neither it goes on. `/unidaw/play/from 0` starts at the
  beginning.
- A start from another app over Ableton Link still begins at the loop start
  or 0.
