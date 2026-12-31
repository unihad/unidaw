# UX review of the menus and views (v0.3)

As of 2026-12-07. Review of the Flow UI (`dawd/ui/flow.html`) after the
layout work of release 0.3 (free arrangement, floating popovers). Goal: a
list of findings with priority; small fixes are done with this review,
larger ones are planned as follow-up work for release 0.3.

## Method

- **Material**: test project "Arrange the layout" (`arrange-layout`, two
  MIDI tracks with 4OSC), fresh browser storage (default layout), unidaw
  without audio device, headless Chromium.
- **Sizes**: 1920×1080 (desktop), 1366×768 (laptop, the size of the
  earlier click-path measurement), 390×844 (phone).
- **Views**: main view, the four dock tabs (Routing, Mixer, Notes,
  Recipes), Layout menu, audio settings, export, guides, about, project
  folder, clip popover, tempo popover, notes editor, reference menus.
- **Automatic checks per view** (script in the browser): controls without
  an accessible name, clickable elements that are not buttons, buttons
  smaller than 24 × 24 px (WCAG 2.2, 2.5.8), text contrast below 4.5:1
  (WCAG 1.4.3), text below 11 px, labels of form fields; a walk with Tab
  through the page; Escape and focus in every popover and dialog.
- **By eye**: the screenshots against `docs/ui-checklist.md` (states,
  ways back, hints) and against the click-path numbers in
  `docs/ui-konzept/auswertung.md` (the dock had 68–73 % of all scroll
  notches; the v0.3 layout is the answer to that and is not measured again
  here).

## What works

- Every control has a name for screen readers (text or tooltip); no
  control without one was found.
- Popovers put the focus into their first field; Escape closes every
  popover, menu and dialog; dialogs give the focus back to the button that
  opened them.
- Floating popovers stay inside the window, also at 1366×768; the desktop
  sizes have no horizontal overflow.
- The phone shows only the main column (timeline, input, dock) and the
  start panel fits.
- Hints are written for the current state (status line, empty panels say
  "Open a project to use …").

## Findings

Priority: **P1** misleads or blocks in a common path · **P2** costs time
or excludes keyboard and low-vision users often · **P3** polish.
Status: **fixed** (in this change), **follow-up** (planned as its own
piece of work for release 0.3), **planned** (already planned before this
review).

| # | P | Where | Finding | Status |
|---|---|---|---|---|
| 1 | P1 | Top bar, phone | At 390 px the top bar is about 840 px wide: the time display is cut, record, audio, layout, guides, about and export are out of reach ([phone](ux-review-v0-3/phone-390x844.png)). | planned |
| 2 | P1 | Mixer tab, 1366×768 | The dock area is about 250 px high: the faders are cut at the bottom, no dB value is visible, Main shows only half a fader ([mixer](ux-review-v0-3/mixer-and-busy-bar-1366x768.png)). | **fixed**: an area is as tall as its open tab needs; Mixer shows every fader with its value (`dock_height_flow`) |
| 3 | P1 | Notes tab, 1366×768 | The piano roll shows about one octave; the hint line is cut ("Click to add a n…"); "Done" takes its own row ([notes](ux-review-v0-3/notes-editor-1366x768.png)). | **fixed**: Notes shows two octaves and the velocity lane; short hint and edit info, header in one line (`dock_height_flow`) |
| 4 | P1 | Top bar | The progress bar of a long command (e.g. the plugin scan) lies over the time display, the meter and the LUFS readout ([mixer](ux-review-v0-3/mixer-and-busy-bar-1366x768.png)). | **fixed** (2026-12-09): the progress is in the status line, the top bar stays free (`topbar_groups_flow`) |
| 5 | P1 | Start | A reload while unidaw is busy showed "Start a song idea" for seconds although a song was open. | **fixed**: nothing is shown until the first answer |
| 6 | P2 | Top bar | Seven buttons on the right are icons only (monitor mix, audio, side panel, layout, guides, about, export); export is an "upload" arrow; settings, help and export sit in one row without grouping ([overview](ux-review-v0-3/overview-1366x768.png)). | **fixed** (2026-12-09): groups Settings, View, Help, Export with a line between them; Settings (gear), Guides, About and Export with a label at 1920 px, at 1366 px Export keeps its label (the others icons with tooltip); the labels go one by one before anything folds (`topbar_groups_flow`) |
| 7 | P2 | Audio settings | One long popover mixes audio device, OSC, MIDI sync out and in, Push 2 and Mackie Control; section titles look like rows; on a wide screen the Push 2 picture stretched it to about 1000 px ([before](ux-review-v0-3/audio-settings-before-1920x1080.png), [after](ux-review-v0-3/audio-settings-after-1366x768.png)). | **fixed**: width max. 30 rem; dialog "Settings" with the sections Audio, OSC, MIDI sync, Controllers and a jump row |
| 8 | P2 | Export, audio settings | Check boxes are dark on dark and hard to see (Stems, batch formats, MTC/Clock) ([export](ux-review-v0-3/export-1920x1080.png)). | **fixed**: drawn by the page, border and checked fill at least 3:1; the batch formats were squeezed to 2 px |
| 9 | P2 | Everywhere | Text below 11 px: panel titles and ruler (10.5 px), tempo tag (10 px), class badge "INSTR" (9.5 px), S/M/A buttons; the M/S/I labels of the LUFS readout at 50 % opacity. | **fixed**: all 11 px or more in the default layout; idle LUFS readout in `--muted` instead of opacity; dark text on the INSTR badge |
| 10 | P2 | Timeline | Small targets: section buttons 14 × 21 px, track buttons ● S M A ✱ 20 px. | **fixed**: section buttons 24 px (sections row 2.25 rem), track buttons 24 px on desktop (20 px only below 900 px), ↗ and ⧉ of a panel head 24 px hit area like × |
| 11 | P2 | Buttons | White text on the accent colour (primary buttons, "on" switches) had 3.3:1. | **fixed**: own fill colour, 4.8:1 |
| 12 | P2 | Panels | The × of a panel was a 16 × 14 px target. | **fixed**: 24 px hit area, same look |
| 13 | P2 | Keyboard | Space on a button reached with Tab started playback instead of pressing the button. | **fixed**: a control reached by keyboard keeps Space; after a mouse click Space plays as before |
| 14 | P2 | Keyboard | Song tree nodes, the main meter and the LUFS readout could not be reached by keyboard. | **fixed**: Tab reaches them, Enter/Space acts |
| 15 | P2 | Keyboard | About 80 Tab stops from the top bar to the analysis panel; no key to jump between areas; clips and sections cannot be reached by keyboard. | follow-up |
| 16 | P2 | Side column | Without a reference the reference panel shows the whole form (stems, range, grid, eight buttons, three menus), mostly disabled; the video panel takes the top of the column without a video ([overview](ux-review-v0-3/overview-1920x1080.png)). | **fixed** (2026-12-08): without content only the way in with one sentence; Describe and Part stay, they work on a track |
| 17 | P3 | Guides | Descriptions were cut at the right edge without "…" ([before](ux-review-v0-3/guides-before-1920x1080.png), [after](ux-review-v0-3/guides-after-1366x768.png)). | **fixed**: two lines, then "…" |
| 18 | P3 | Guides | 22 entries without grouping or search; "· test project" on every entry. | **fixed** (2026-12-08): headings per group (field `group` of the guide), filter field, no "· test project" |
| 19 | P3 | Notes tab | The empty state offered only "Draw a MIDI clip", not how to edit an existing clip. | **fixed**: names the double click on a clip |
| 20 | P3 | Clips | The clip buttons appear only on a selected clip; the icons Q, ⤓, ±, ⧉ need the tooltip to be understood ([clip](ux-review-v0-3/clip-popover-1366x768.png)). | **fixed** (2026-12-08): the first selected clip names every button in the status line; the bar stays on the selected clip only ([decision](decisions/2026-10-31-clip-leiste-nur-gewaehlt.md)) |
| 21 | P3 | Export | "Analyze" sits in the export popover; "Batch" and "Export" side by side without saying which writes one file. | **fixed** (2026-12-08): no Analyze (Analysis panel); "Export file" / "Export stems" on top, "Batch export" under its own heading |
| 22 | P3 | Routing, Mixer | "+ Add plugin… (scan)": "(scan)" is a technical word. | **fixed** (2026-12-08): "+ Add plugin…", status line "looking for installed plugins …" |
| 23 | P3 | Tracks | A MIDI track has an empty main row and its clip in the lane row below ("Keys.1"); at first sight the clip seems to belong to another track. | **fixed** (2026-12-08): a track with one playing lane and no clips of its own shows the lane's clips in its own row, no lane row below; two or more lanes stay as rows (the lanes in the model are unchanged) |
| 24 | P3 | Reference | Label "Track –:" while no track is selected; a lone "Off" under "Allow from" in the audio settings. | "Off": **fixed**, every status is a labelled row; "Track –:": **fixed** (2026-12-08), "Select a track:" |

## Follow-up work

Grouped by area; each is its own piece of work for release 0.3:

1. **Mixer and Notes usable at 1366×768** (#2, #3): the dock gets the
   height its tab needs, or the tab scrolls with the important parts on
   top (fader with value, piano roll with at least two octaves) — done
   2026-12-08 (`dock_height_flow`).
2. **Order the top bar** (#4, #6): progress outside the transport,
   buttons grouped (settings, view, help, export) with labels or a menu;
   together with the phone top bar (#1, planned) — done 2026-12-09
   (`topbar_groups_flow`).
3. **Settings as a dialog with sections** (#7, #24): audio, OSC, MIDI
   sync, controllers each as a section; labelled options.
4. **Readability: text size, contrast, targets** (#8, #9, #10): at least
   11 px, visible check boxes, 24 px targets in timeline and track headers
   — done 2026-12-08 (`readability_flow`).
5. **Keyboard operation between areas** (#15): jump between areas (F6),
   reach clips and sections, fewer stops in the top bar — F6 / Shift+F6,
   arrow keys and Enter on clips and sections done 2026-12-09
   (`keyboard_areas_flow`); the stops of the top bar stay.
6. **Empty states of the side column** (#16): reference and video panel
   compact until there is something to show.
7. **Small findings** (#18, #20–#24): guides grouped, clip buttons,
   wording, export actions, look of MIDI lane rows — done 2026-12-08.

## Changes with this review

All in `dawd/ui/flow.html`, checked by `ux_review_flow`
(`tests/ux_review_check.js`):

- `--accent-strong` (#6b5cf0) as fill behind white text — primary
  buttons, "on" switches, drop label.
- `.lclose::after` enlarges the hit area of the panel × to 24 px.
- Space: the element that got the focus by keyboard (recorded at
  `focusin`, because Chromium sets `:focus-visible` on any key press)
  keeps Space for itself; otherwise Space plays.
- Song tree nodes other than the current one: `tabindex`, role button,
  Enter/Space continue there. Main meter and LUFS readout: role button,
  Enter/Space analyze the song.
- `#app.loading` until the first `treeState`: start panel and "Open a
  project to use …" stay hidden.
- Audio settings at most 30 rem wide; guide entries wrap, two lines of
  description; Notes empty state names the double click.
