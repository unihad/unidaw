# Warp markers act in real time

- **Status:** accepted — implemented in branch `warp-echtzeit`
- **Date:** 2026-10-31 (manual check: build real-time warp
  right away, do not first just shrink the range)

## Context

`warpClip` rendered the whole source file offline on every change
(Rubberband with keyframe map) to `media/<name>-warp<N>.wav`. For a stem
of ~220 s this took 5.1–5.6 s, the message thread stood still that long,
every change wrote 77 MB. In Ableton Live a moved marker acts at once.
The engine's real-time warp only hit the beats to ±20 ms or ~90 ms and
was therefore off.

## Decision

- The engine computes warp markers in real time during playback and in
  the render: one Rubberband stretcher, its ratio per fed chunk from the
  marker map (patch `dawd/patches/tracktion-warp-realtime.patch`).
- The clip plays the original file; the markers stay `DAWDWARP` on the
  clip (`realtime`), dawd passes them to the engine via
  `EngineBehaviour::getWarpPointsForClip`.
- No render, no file per change, no loading indicator in the Flow UI.
- Accuracy as before: onsets on the markers ±5 ms.

## Consequences

- `warpClip` answers in 0.01 s instead of 1.7 s (200 s source, own
  instance) or 5.6 s (live instance).
- Projects from before: `playWarpSources` switches warped clips to the
  original file on load; `treeCompact` cleans up the old `-warp` files as
  soon as nothing points to them any more.
- Paths b (hybrid with background render) and c (render only the used
  range) are not needed; c stays as a measuring point (0.22 s).
