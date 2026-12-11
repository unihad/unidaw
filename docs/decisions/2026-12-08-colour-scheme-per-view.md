# Flow UI: a colour scheme per view, from a fixed set

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-08
- **Extends:** [2026-12-06-ui-layout-and-view-model](2026-12-06-ui-layout-and-view-model.md)
  — the view format gets the field `color`.

## Context

Views make the Flow UI look very different per task, but every view had
the same colours. With several views in use, and pop-out windows next to
each other, it was not clear at a glance which view a window shows. The
open question was a fixed set of schemes or a free accent colour; every
scheme must keep the text readable.

## Decision

1. **A view has a colour scheme** in its JSON: `color`, one of `violet`,
   `blue`, `teal`, `green`, `amber`, `rose`. Missing = `violet` (the
   colours before this decision). `saveView` refuses any other value.
2. **A fixed set, no free colour.** Each scheme is checked once for
   contrast: white text on `--accent-strong` (primary buttons) at least
   4.5:1, the accent and the muted text on the tinted panels at least
   4.5:1. A free colour could break this, and six clearly different
   hues are enough to tell views apart.
3. **What the scheme colours:** the accent (focus, selection, active
   buttons, primary buttons), a 5 % tint of the surfaces, and a 3 px
   stripe on top of the top bar. The colours of the material stay the
   same in every scheme (audio, MIDI, record, favourite, OK, warning):
   they carry meaning.
4. **All windows of a view** show its scheme: the main window tells its
   pop-out windows.
5. **The View menu** has a row "Colour of this view" with one swatch per
   scheme and a dot in the colour of each view in the list. Choosing a
   colour is an unsaved change like a moved panel (dot in the View
   button); Save keeps it, Reset to saved drops it.
6. **The built-in views** have one scheme each: Arrange violet, Mix blue,
   Analyze teal, Record amber, Produce with the agent green.

Rejected:

- A free accent colour (colour picker): contrast not guaranteed, and
  close hues do not help to tell views apart.
- Light themes per view: a second set of all surface and text colours,
  more than this task needs.
- Colour per window instead of per view: the windows of one view belong
  together; different views are what needs telling apart.

## Consequences

- A new scheme = an entry in `VIEW_COLORS` (flow.html), a
  `[data-scheme]` rule in its CSS and the name in `viewColors`
  (`ops/Views.cpp`), with the contrast checks of the test.
- `listViews` names the colour of every view.
