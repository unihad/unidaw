# Flow UI: sidebar for reference and analysis, dock with tabs

- **Status:** accepted — built 2026-10-30 on branch `ui-seitenleiste`
  (concept: `docs/ui-konzept-dock-referenz.md`)
- **Date:** 2026-10-29
- **Basis:** concept [`docs/ui-konzept-dock-referenz.md`](../ui-konzept-dock-referenz.md),
  sketch `docs/ui-konzept/v2-seitenleiste.html` (variant B), measurement
  from UI reproduction run 1 (`tools/ui_replay/`).

## Context

The UI reproduction run replayed three agent runs in the Flow UI. The dock
cost 87 % of all mouse wheel notches: routing with plugin cards, recipes
and reference are stacked, open cards stay open. Only 9–17 of 77–109
steps per run worked without scrolling, switching or hover. At 1366×768
a toast covered the reference buttons, analysis results disappeared
after 3.2 s, the same reference range was entered again up to 47 times,
54 of 77 file dialogs only loaded the reference or one of its stems.
Goal: actions you do together are visible at the same time
without scrolling or clicking.

## Decision

1. **Layout variant B:** right column "Reference + Analysis" — at the top
   the reference (range chip, source, parts, fields, song and track
   buttons, rare buttons in menus), below it the analysis panel down to
   the bottom. The dock at the bottom gets tabs (Routing · Mixer · Notes ·
   Recipes), independent of the Collect/Select/Process mode.
2. **Messages in a status line at the bottom** instead of a toast; results
   go into the analysis panel, the status line only reports.
3. **Set the reference range once** (source, start/end, BPM, first
   downbeat); all reference buttons use it. Stored in the browser per
   project (localStorage), no new op.
4. **One plugin card at a time**, next to the chain in the routing tab,
   with preset search, parameter search and a number field per parameter.
5. **Stems of the reference automatically as a source** (Mix | Vocals |
   Bass | Drums | Other) from the stem cache; if they are missing, a click
   on a stem button separates them (job with progress) — no upload.

Plus from the concept: a click on the track header sets the target for
Voice/Drums/Match/Tune and recipe apply, also on MIDI tracks; UI paths for
describeVoice, describeTimbre, describeDrums, compareStems, audioToMidi
and analyze with a range or file in the analysis panel.

## Consequences

- The timeline gets narrower (1366×768: 806 instead of 1062 px).
- Estimated, the dock notches in 1920×1080 drop from 17,379 to ~373,
  clicks −9 on balance; hidden dock targets and "result not in view" to 0
  (model, section 6 of the concept). Re-measure with `tools/ui_replay/`
  after the build.
- `docs/ui-checklist.md` gets the new patterns (tabs, status line, range
  chip, analysis panel).
