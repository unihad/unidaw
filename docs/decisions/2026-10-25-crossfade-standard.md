# Crossfades on by default, also in existing projects

- **Status:** accepted — implemented
- **Date:** 2026-10-25

## Context

Since the merge `clips-arrangement` (0e522a1) there are crossfades between
overlapping clips of a lane (`setClip {crossfade}`, autoCrossfade of the
engine). The agent's default was: a switch per clip, off; the curve
linear.

## Decision

- Crossfade is **on by default** — for new clips and for clips in
  **existing projects** (on load). Overlapping clips fade across the
  overlap instead of adding up. Switching off per clip stays
  (`setClip {crossfade: false}`, ⋈ in the lane).
- Curve of the crossfades by default **convex** (equal power, no level
  dip with different material).

## Consequences

- Older mixes with overlapping clips can sound different.
- A crossfade that was switched off must stay stored (an "off" must not
  turn "on" again on load) — the implementation needs a marker that tells
  "never set" from "off".
- Tests that add up overlaps change.

## Implementation

- "Never set" = clip without the property `autoCrossfade` in the edit:
  `refreshAutoCrossfades` (after every mutation, on load, on the render
  of another node) switches it on. `setClip {crossfade: false}` stores
  `autoCrossfade="0"` — that stays off.
- Curve: the engine only knows one curve per side (fade and crossfade
  shared). As long as `fadeCurve` was never set (marker `dawdAutoCurve`),
  dawd sets convex on the side that crossfades, otherwise linear — normal
  fades stay linear. `fadeCurve auto` gives the curve back to dawd.
  Older projects with a set curve keep it.
- Comp boundaries (`compLane`, overlapping parts) thus also fade convex.
