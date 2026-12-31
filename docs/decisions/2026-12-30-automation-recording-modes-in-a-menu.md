# Automation recording: latch, touch and write in a menu next to the button

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-30
- **Changes in part:** [2026-12-05 one record button](2026-12-05-automationsaufnahme-ein-knopf.md)

## Context

Since 2026-12-05 the record-automation button is one on/off switch that arms
latch; touch and write were only in the API. In a practical test of all
features they had no way in the Flow UI. A button that cycles through the
modes was not understandable before, so it does not come back.

## Decision

- The button stays one on/off switch, on = latch.
- A small arrow next to it opens a menu with latch, touch and write, one
  sentence of explanation each. A click arms that mode. The button shows
  "touch" or "write" as text and a click on it turns recording off.
- The chosen mode is not remembered: after off, the button arms latch again.
  Write replaces every curve in the song, so it never comes back by itself.
- The result of a pass (`recorded`) carries the name of every target
  (`label`, "Chords · Volume"); the status line shows it instead of the id.

- Write starts with the value the control shows at play (the curve value, or
  what was set since), holds it until the first move and the new value until
  stop. Any other start would change a song nobody touched.

## Consequences

- Test: `automation_modes_flow`, test project and guide `automation-modes`.
