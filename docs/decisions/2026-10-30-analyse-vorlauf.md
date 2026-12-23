# Render with a time window gets a fixed pre-roll

- **Status:** accepted — implemented in branch `analyse-vorlauf`
- **Date:** 2026-10-30

## Context

`analyze {track, start, end}` only rendered the window `[start, end]`. A
freshly loaded instrument started there from silence, later measurements
inherited the state (reverb, envelope) of the previous render. Surge XT
"Cyber Pad", window 2.00–2.06 s: first measurement −44.0 dB, second
−32.3 dB, full render 0–3 s −30.6 dB.
This is where the −76 dB from the long list ([K]) came from.

## Decision (option B)

- A render with a time window (`renderMixRange`) also renders a fixed
  pre-roll of 2 s before `start`; if `start` is below 2 s, from 0 s.
- Only the window is measured. A file the user gets (recipe audition,
  stems from `separateStems`) does not contain the pre-roll.
- Rejected: render from song or section start; only warn.

## Consequences

- Applies to all callers of `renderMixRange`: `analyze`,
  `compareReference`, the analysis ops via `loadAnalysisSource`
  (`describeVoice`, `detectTempo` …, also the second render for
  `renderSpread`), `separateStems`, `compareClasses`, `findSamples {like}`,
  the recipe audition.
- Limiters measure their gain reduction only in the window
  (`resetStats (from)`).
- A render with a window costs up to 2 s more render.
- Still open: a window that starts before 2 s still inherits the rest of
  the previous render; envelopes longer than 2 s restart at the start of
  the pre-roll. Both closed by
  [2026-12-11-analysis-render-from-silence](2026-12-11-analysis-render-from-silence.md).
- Details: `ARCHITECTURE.md` (analysis), `docs/engine-bewertung.md`, MCP
  docs on `analyze`.
