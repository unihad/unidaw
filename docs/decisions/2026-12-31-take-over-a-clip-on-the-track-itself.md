# A take over a clip on the track itself moves that clip to a lane

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-31
- **Extends:** [2026-10-29](2026-10-29-ueberlappung-fehler.md) and
  [2026-12-30](2026-12-30-insert-goes-next-to-the-clips-that-play.md)

## Context

A bounce and the audio a song starts with lie on the track itself, not on a
lane. The check for an overlap looked only at the playing lane. A new clip
over such a clip was not refused, and both sounded on top of each other. A
take did not help either: the track is the bus of its lanes, so its own clips
play next to every lane and cannot fall silent alone.

## Decision

- **A clip on the track itself counts like one on the playing lane.**
  `addClip`, `addMidiClip` and `moveClip`/`duplicateClip` with `toTrack`
  refuse an overlap with it and name it.
- **A take over it** (`newLane: true`, `newLane: "overlap"`, or a file of the
  other type) first moves the clips of the track to a lane: the playing one
  if there is room, else one of their own. The take then mutes that lane, and
  a click on its name plays it again. One undo step for all of it.
- At a free place nothing moves: the clips on the track and the lane both
  play, as before.

## Consequences

- After such a take the clip has another track index. The track name still
  finds it, and a favorite follows.
- A recording still leaves the clips on the track alone: they play along.
