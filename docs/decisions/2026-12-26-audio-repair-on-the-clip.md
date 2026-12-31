# Audio repair: own linear prediction, the repairs are data on the clip

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-26

## Context

Recordings have faults a cut cannot fix: clicks, and a noise at one spot (a
chair, a whistle, a cough) over sound that should stay. unidaw shall rebuild
such spots from their surroundings, by hand in the UI and through ops.

## Decision

- **Own signal processing, no learned model, no new dependency.** Clicks:
  linear prediction finds samples that do not follow from the sound around
  them and solves for their values. Regions (time x frequency): the sound
  before and after is carried on through the region, shaped noise fills the
  rest, only the marked band changes.
- **The repairs are data on the clip**, like pitch correction: the recorded
  file stays, every change renders it again with all repairs. Each click and
  each region can be taken back on its own, at any time.
- **Fixed order**: repair, pitch correction, clip FX. The later steps work on
  repaired audio; a clip that already has one of them refuses a repair and
  names the way back, instead of rendering the later steps again unasked.
- **When in doubt no click**: waveform edges and hard note starts stay as they
  are. A missed click can be marked by hand; a softened attack goes unnoticed.
- **UI**: a mode of the Audio editor (Repair, like Pitch), no panel of its
  own.

## Consequences

- `THIRD_PARTY_LICENSES.md` needs no new row.
- A region cannot bring back a note that started inside it, and is limited
  to 5 s.
- Not in this version: removing steady noise or hum over a whole clip, repair
  of clipped peaks, brush or lasso selection, several clips at once.
