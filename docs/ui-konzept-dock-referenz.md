# Concept: untangle the dock, reference area, analysis panel (flow UI)

As of 2026-10-29 ·
**Draft — the maintainer decides, then build.** Nothing is changed in the
real UI (`dawd/ui/flow.html`).

Basis: UI replay run 1 (`$AGENT_DAW_RUNS/ui-replay-1/`, run folder not in
the repo, `BERICHT.md`, `TABELLEN.md`, `records.jsonl` per run and window
size). Sketches: `docs/ui-konzept/` (static HTML, open in the browser).
All numbers: `docs/ui-konzept/auswertung.md` (generated, see
"Recalculating").

## In short

- **The dock costs 87 % of all mouse-wheel notches** (17,379 of 19,957 at
  1920×1080; 1366×768: 19,975 of 21,674). Reason: routing with all open
  plugin cards, recipes and reference are stacked in one container.
- **Five working sets** emerge from the logs (section 2). The biggest:
  *track sound* = track header + chain + plugin card + voice/drums +
  result.
- **Three sketches** (A tabs, B sidebar, C reference track) bring the dock
  notches in the model down to 316–464 (−98 % against measured, −90 to
  −92 % against the rebuilt current dock with the same content). Covered
  dock targets and "result not in view" fall to 0.
- **Recommendation: variant B (sidebar "Reference + Analysis" on the
  right).** The fewest tab switches (80 instead of 148), also saves clicks
  overall (−9), fits in 1366×768 without scrolling, no card over the
  timeline.
- **Most of the gain comes from the shared building blocks**, whichever
  variant: dock tabs instead of a stack, one plugin card with search,
  reference area with source (stems without upload), analysis panel,
  status line instead of toast. Build order in section 6.
- Open decisions: section 7 (five questions with options).

## 1 Method and limits

- **Element groups.** Every control used in the log (field `desc` in
  `ui.elems`) is assigned to a group (rules in
  `tools/ui_replay/konzept.py`, `RULES`), e.g. "Dock: plugin card",
  "Dock: reference track buttons", "Timeline: clips" (the report shows
  these group names in English; the script still prints them in German). No description was left
  without a group.
- **Notches per area.** An op with elements in only one area counts fully
  there. For mixed ops (e.g. track header + voice) the timeline share is
  estimated with the mean of pure timeline ops of the same group; the rest
  counts toward the dock.
- **Working sets.** A working step = a node in the tree (`step`). The kind
  of step comes from the agents' node label ("Bass: Klang", "Drums:
  Noten", "Song: Mix" …). Per kind: which groups occur in how many steps
  and what they cost in notches.
- **Measuring the sketches** (`tools/ui_replay/skizze_mess.js`, Playwright
  like the replay run): per sketch and window size, screenshots and the
  position of every control (`data-ctl`): tab, scrolling container, offset
  in it, in view without scrolling, covered (status line on), size, in a
  menu. All elements of variants A–C are ≥ 24 px, none is covered.
- **Model** (`konzept.py --model`): the same op sequence of the three runs
  runs against the geometry of the sketch. Per dock element: tab switch (1
  click, if another tab is open), menu (1 click), scrolling in the
  container by the same rule as `meter.js` (target 40 px inside, 100 px per
  notch, scroll position stays per container). Parameters sit at a fixed
  row of the card per name (40 rows). Timeline, tree and popover stay as
  measured.
- **Why not the replay tool directly against the sketch:** the drivers
  (`drivers.js`) need a running unidaw and the real DOM of the ops
  (replies, ids, state). A static sketch has neither. So: measure the
  geometry of the sketch, take the op sequence from the logs.
- **Calibration.** The current dock is rebuilt in
  `docs/ui-konzept/v0-heute.html` with the same content as the sketches (6
  tracks + master, three open cards, 8 recipes, reference). The model gives
  4,066 dock notches there (1920) instead of 17,379 measured: in the real
  run there was more content in the dock (more tracks and chains, many open
  cards, all recipes). The saving is therefore given twice: against
  measured and, cautiously, against the rebuild with the same content.
- **Limits.** Content of the sketches is fixed (6 tracks, one card with 40
  parameters). With 15+ tracks the chain list in A–C also needs scrolling;
  remedy: a click on the track header brings the track's chain into view.
  The strategy of the "human" from the replay run stays (reservations in
  the report).

## 2 Analysis: what is needed together

### Where the scrolling is (all three runs)

| Area | 1920×1080 ops | Notches | Share | 1366×768 notches | Share |
|---|---|---|---|---|---|
| Dock (dock elements only) | 306 | 13,530 | 68 % | 15,834 | 73 % |
| mixed (dock + timeline/header) | 92 | 4,109 | 21 % | 4,330 | 20 % |
| Timeline | 193 | 2,159 | 11 % | 1,325 | 6 % |
| Tree, popover, header bar | 309 | 159 | 1 % | 185 | 1 % |

Most expensive dock groups (1920, notches pro rata): plugin card 4,500
(100 ops), reference track buttons 2,273 (66), routing chain 2,200 (55),
reference song buttons 1,880 (60), mixer 1,637 (30), load reference 1,306
(77), recipes 988 (36).

### Working sets (1920×1080, share of the steps of this kind)

| Kind of step | Steps | Notches | needed together |
|---|---|---|---|
| Track sound | 92 | 7,817 | plugin card 36 %, reference voice/drums 21 %, analysis 21 %, chain 18 %, (recipes 13 %, track header 12 %, load reference 12 %) |
| Notes | 85 | 3,743 | timeline clips 32 %, track header 25 %, zoom/ruler 18 %, piano roll 15 %, (load reference 13 %, voice 11 %) |
| Track mix | 41 | 1,927 | mixer 54 % |
| Sum / song sound | 39 | 3,984 | load reference 44 %, plugin card 41 %, compare/tempo/key 41 %, analysis 28 %, chain 26 % |
| Reference analysis (start) | 14 | 948 | load reference, song buttons, stems/to MIDI, sections, track header (21–29 % each) |
| Apply recipe | 6 | 959 | recipes 83 %, track header 50 %, compare 50 % |
| Arrangement | 5 | 579 | sections, zoom (60 % each) |

From this, five sets that should be visible at the same time without
scrolling and clicking:

1. **Sound of a track:** track header (choose target) · chain of the track
   · one plugin card · reference source (usually a stem) · voice/drums ·
   last result · analyze of the track.
2. **Sound of the sum:** master chain · card · compare · analyze song/
   section · result.
3. **Mix:** mixer · compare/analyze.
4. **Notes:** timeline clips · piano roll · (voice against the stem).
5. **Read the reference:** source · range (parts from structure) ·
   tempo/key/structure · stems/to MIDI · sections of your own timeline.

Most frequent pairs in the same step (without tree/header bar): plugin card
+ chain (30 steps), load reference + voice/drums (25), load reference +
compare (24), voice/drums + track header (24), analysis + plugin card (17),
compare + plugin card (16).

### Where the current dock costs scrolling and switching

- **Stack instead of side by side:** reference at the very bottom, above it
  recipes and routing with all open cards. Every reference op scrolls past
  routing and recipes, every card sits below all chains
  (`befunde/dock-pluginkarten-1920.png`).
- **Mode clicks:** routing, recipes, reference exist only in process mode
  — 39 clicks on "Process" just for the dock; 35 simple/mixer switches.
- **Load reference 77×** (file dialog): 54 of them reload the reference
  itself or one of its stems, because the UI knows only one file.
- **Range cannot be remembered:** 149 reference ops carry a range; the same
  one comes back again and again (rebuild 112.74–127.52 s ×47, style
  13.31–53.27 ×18, remix 58.624–79.94 ×11). The UI does not know it (gap or
  prompt).
- **Result gone:** 114 results are outside the view (below the reference
  bar), 96 only in the toast (3.2 s).
- **Toast over the dock:** 39 (1920) or 134 (1366) covered dock targets.

## 3 Shared building blocks (in all three variants)

- **Dock with tabs** instead of a stack: Routing · Mixer · Notes · Recipes
  (A additionally: Reference & analysis). Tabs are independent of the mode
  collect/select/process (today finding 8 in the report).
- **One plugin card at a time**, next to the chain (B, C) or as a popover
  over the timeline (A). In the card: preset search, **parameter search**,
  **number field** per parameter (report, proposal 4), note "40 of 312
  parameters".
- **Reference area** (section 5): source + range + BPM + first downbeat,
  set once, all reference buttons use it; always visible as a chip.
- **Analysis panel** instead of toast (section 5).
- **Status line at the bottom** (own row, 28 px) instead of toast: covers
  nothing. Results go to the analysis panel, the status line only reports.
- **A click on the track header sets the target** for voice/drums/match/
  tune and recipe apply, also on MIDI tracks (report, finding 4; the target
  name is on the buttons: "Track Bass: Voice …", "Apply to Bass").

## 4 Variants

Sketches are clickable: tabs, chain slot opens the card, parameter search,
source and parts set the range, reference buttons put a result in the
panel, "Compare stems" opens the pair dialog, track header chooses the
target; in C dragging on the waveform sets the range. Values are invented
examples.

### A — Dock with tabs (`docs/ui-konzept/v1-reiter.html`)

- Dock at the bottom as today (45 %), tabs Routing · Mixer · Notes ·
  Recipes · **Reference & analysis**. On the right of the tab bar the range
  chip.
- Plugin card as a popover over the timeline (the tab bar stays free).
- Reference tab: on the left source, range, all buttons flat; on the right
  the analysis panel.
- Photos: `shots/v1-reiter-1920x1080.png`, `shots/v1-reiter-1366x768.png`,
  reference tab `shots/v1-reiter-reference-1920x1080.png`,
  `shots/v1-reiter-reference-1366x768.png`.
- Plus: smallest rebuild, timeline full width.
- Minus: the sound set needs switching routing ↔ reference (148 tab
  switches); card popover covers track headers (27/31× in the model the
  timeline is needed afterwards); in 1366×768 the "Make" row no longer fits
  (scrolling in the tab); result visible only while the reference tab is
  open.

### B — Sidebar "Reference + Analysis" (`docs/ui-konzept/v2-seitenleiste.html`) — recommended

- Right column (368 px; below 1500 px width 320 px, tree then 240 px): at
  the top reference (chip, source, parts, fields, song and track buttons
  direct, Describe/Part/Make as a menu), below it the analysis panel down to
  the bottom.
- Dock at the bottom (42 %) with tabs Routing · Mixer · Notes · Recipes; in
  routing the chains on the left, the card of the chosen slot on the right.
- Photos: `shots/v2-seitenleiste-1920x1080.png`,
  `shots/v2-seitenleiste-1366x768.png`.
- Plus: sound set and sum set fully in one view (track header, chain, card,
  voice/compare, result); reference and result visible in every tab and
  mode; fits in 1366×768 without scrolling.
- Minus: timeline narrower (1366: 806 px instead of 1062 px width); rare
  buttons behind menus (32 menu clicks over three runs).

### C — Reference track over the timeline (`docs/ui-konzept/v3-referenzspur.html`)

- Fixed track at the top: header with file and source (Mix/Vox/Bass/Drm/
  Oth), next to it chip, compare, voice, drums direct, Detect/Sound/
  Describe/Part/Make as menus, below it the whole reference as a waveform
  with its parts; **range by dragging**, a click takes a part.
- Dock at the bottom split: tabs on the left (card next to the chain),
  analysis panel on the right.
- Photos: `shots/v3-referenzspur-1920x1080.png`,
  `shots/v3-referenzspur-1366x768.png`.
- Plus: range directly on the material (dragging like in the ruler);
  timeline full width.
- Minus: timeline loses ≈ 82 px of height (1366: ≈ 116 px, the buttons
  wrap to two rows); more menus (68 menu clicks); analysis panel only as
  tall as the dock.

## 5 Reference area, analysis panel, missing UI paths

### Set the reference area once

- **One object:** source · start · end · BPM · first downbeat. This is
  exactly the shape of the API (`reference: {file, start, end, bpm,
  firstDownbeat}` for compareVoice/compareDrums/matchSound/tuneSound/
  compareStems/compareSeparated; `file/start/end/bpm/firstDownbeat` for
  detectKey, analyzeStructure, findRepeats, describeLayers, describe*,
  audioToMidi; `referenceStart/End` for compareReference and
  compareClasses — MCP docs in `mcp/unidaw_mcp.py`).
- **Setting:** part chips from "Structure" (one click), fields, "From
  section" (length of the chosen section), in C dragging on the waveform.
  BPM and first downbeat come from "Tempo" and are prefilled.
- **Source:** Mix · Vocals · Bass · Drums · Other (stems of the reference,
  without upload; the stem cache already sits under
  `~/.config/unidaw/stems/<reference> <range>/`, evidence: compareStems
  parameter in the style run) · layer files from Layers/Split · own renders
  · "Load file…".
- **All reference buttons use it**, none asks by prompt any more (today:
  Classes, Repeats, Layers, Match, Tune, Cross-check). The chip "Ref Bass
  112.74–127.52 s · 130 BPM" shows what is being calculated with; "Whole" =
  whole file.
- **Effect (model, three runs):** 149 reference ops with a range need 64
  times "set range"; 54 file dialogs go away, in return 39 clicks on the
  source; 23 file dialogs remain (foreign files). The memory load "typed
  112.74 six times" goes away.

### Analysis panel instead of toast

- List of results, newest on top and marked, stays (also across tabs and
  modes); per entry: what (Analyze, Compare, Voice …), target and range
  ("track Bass · section Chorus", "ref Bass 112.74–127.52"), values, note.
- Head: **Analyze** with target (Selected track · Song · Reference source ·
  File…) × range (Selected section · Whole · Ruler selection · Reference
  range). Replaces the detour through the export popover (32× in the model)
  and the 4 px tall track meter as a button.
- Effect (model): result not in view 114 → 0; 96 results that today stand
  only 3.2 s in the toast stay in the panel.

### UI paths for analysis ops without a UI path

| Op (count without UI path, 1920) | Path in the sketches | Parameters from the UI |
|---|---|---|
| describeVoice (9), describeTimbre (14), describeDrums (6) | "Describe" (A: row, B/C: menu) with switch **Reference \| \<track\>** | Reference: `file` = source, `start/end/bpm/firstDownbeat` = range. Track: `track` = chosen track, `section` = chosen section (so 9× in the style run) |
| compareStems (3) | "Compare stems" (Make) → dialog with pairs, suggested from the names (Vox ↔ Vocals …) | `pairs[{track, file}]` from the dialog, `reference` = range, `section` = chosen section |
| audioToMidi (1) | "Notes only" (Make) next to "To MIDI"; notes appear in the analysis panel, there "Add as clip" | `file` = source, range, mode (melody/bass/all/chords) |
| analyze with time window (22) | Analyze, range "Ruler selection" (drag a selection in the ruler) or "Reference range" | `start/end`, with target track plus `track` |
| analyze with file (13) | Analyze, target "File…" or "Reference source" (renders and layer files are in the source list) | `file`, optional `start/end` |
| compareVoice/compareDrums against a render (5) | Voice/drums with its own side "File…" instead of track (option in the button menu) | `file` instead of `track` |

## 6 Estimate per variant

Model over all three runs; "today" = measured in the replay run.

| | today | A tabs | B sidebar | C reference track |
|---|---|---|---|---|
| **1920×1080** notches total | 19,957 | 2,894 (−85 %) | 2,951 (−85 %) | 2,959 (−85 %) |
| of which dock | 17,379 (rebuild same content: 4,066) | 316 | 373 | 381 |
| new clicks: tab / menu / source / card out of the way | — | 148 / 0 / 39 / 27 | 80 / 32 / 39 / 0 | 80 / 68 / 39 / 0 |
| saved clicks: mode / simple-mixer / export popover / file dialogs | — | 39 / 35 / 32 / 54 | same | same |
| **Click balance** (new − saved) | — | **+54** | **−9** | **+27** |
| covered dock targets | 39 | 0 | 0 | 0 |
| Result not in view | 114 | 0 | 0 | 0 |
| Steps without uncovering (of 266) | 31 | 46 | 50 | 50 |
| … plus ✎ on the node always visible | — | 108 | 112 | 112 |
| **1366×768** notches total | 21,674 | 2,102 (−90 %) | 2,163 (−90 %) | 2,163 (−90 %) |
| of which dock | 19,975 (rebuild: 4,443) | 403 | 464 | 464 |
| new clicks: tab / menu / source / card out of the way | — | 144 / 0 / 39 / 31 | 77 / 32 / 39 / 0 | 77 / 68 / 39 / 0 |
| **Click balance** | — | **+57** | **−9** | **+27** |
| covered dock targets | 134 | 0 | 0 | 0 |
| Steps without uncovering (of 265) | 30 | 40 | 49 | 49 |

- **Remaining notches in the dock** are almost only parameters further
  down in the card (98–107 cases). With parameter search these become 1
  click + ~5 keys each instead of scrolling.
- **Steps without uncovering** rise only moderately with the dock alone:
  the biggest remainder is hover (✎ note on the tree, 103 steps), then
  timeline scrolling (77) and popovers (instrument, clip, tempo). With ✎
  always visible on the current node (report, proposal 9) it is 108–112 of
  266.
- **Set range**: 64 actions for 149 ops (same in all variants).
- The numbers between B and C hardly differ; the difference is in menu
  clicks, timeline height and where the range is set.

### Recalculating

```bash
NODE_PATH=~/dev/unspill/node_modules node tools/ui_replay/skizze_mess.js docs/ui-konzept/mess.json
python3 tools/ui_replay/konzept.py $AGENT_DAW_RUNS/ui-replay-1 --model docs/ui-konzept/mess.json > docs/ui-konzept/auswertung.md
```

## 7 Recommendation and build order

**Recommendation: B.** Reasons:

- The two most expensive working sets (track sound 7,817 notches, sum
  3,984) need card, reference and result at the same time. Only B (and C)
  show that without switching; B with fewer menus than C.
- Click balance: B −9, C +27, A +54 — with the same notch saving.
- 1366×768: B fits without scrolling; A must scroll in the reference tab,
  C costs a second button row and timeline height.
- No card over track headers (A: 27–31 conflicts).
- Cost of B: timeline narrower. Remedy: sidebar collapsible like the tree
  (`#sideBtn` already exists for the left).

**Build in steps** (each useful on its own, each checked with the replay
tool):

1. Status line instead of toast; track header sets the target also for
   MIDI tracks (finding 4, in progress in parallel).
2. Dock tabs instead of a stack, independent of the mode; one card at a
   time with parameter search and number field.
3. Analysis panel (results stay, Analyze with target × range).
4. Reference area with source (stems, layer files, renders) and chip;
   prompts gone; Describe/Compare stems/Notes only.
5. Layout B (sidebar) — or the chosen variant.

Steps 1–4 are the same in all variants. After that, repeat the replay run
and check against this estimate.

## 8 Open decisions

1. **Layout:** (a) A tabs · (b) **B sidebar** · (c) C reference track.
   Recommendation (b) — fewest switches, fits in 1366×768.
2. **Messages:** (a) **status line at the bottom**, results into the panel
   · (b) toast stays, but at the top over the timeline · (c) toast as
   today, just not over the dock. Recommendation (a) — covers nothing; a
   toast at the top center covered the sections (A, B in 1366×768) or the
   reference buttons (C) in the first measuring run of the sketches.
3. **Where the reference range lives:** (a) **in the browser per project**
   (like the reference file today, `localStorage`) · (b) in the project via
   a new op, agent and UI share it · (c) only until reload. Recommendation
   (a) — no API rebuild; (b) later, if agents should read it.
4. **Plugin cards:** (a) **one card at a time** next to the chain, with
   search and number field · (b) several open cards as tabs · (c) as today
   all below each other, but collapsible. Recommendation (a) — 30 steps
   need card + chain together, hardly ever two cards at once.
5. **Stems of the reference as source:** (a) **offer automatically** if
   they are in the stem cache, otherwise "Stems" fills them · (b) only
   after a click on "Stems" · (c) upload as today. Recommendation (a) —
   saves 54 file dialogs.
