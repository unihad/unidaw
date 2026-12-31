# UI replay run (`tools/ui_replay/`)

Replays the op sequence of an agent run through the Flow UI (Playwright,
headless Chromium) and measures the operating effort. Not part of the suite.

## Procedure

1. **Pull the logs** (streaming, only the time windows in `extract.py`):

   ```bash
   python3 tools/ui_replay/extract.py ~/dev/agent-daw/events.jsonl <ops-folder>
   ```

   Writes `<ops-folder>/<run>.ops.jsonl` (seq, ts, op, params, result).

2. **Rebuild the material** (once): `--config` template, stems, samples and
   recipes the runs had. The original run folders are not needed.

   ```bash
   python3 tools/ui_replay/material.py --ops <ops-folder> --out <material>
   ```

   Reads the user's config (never writes it) and the logs. Real: references,
   the stems of whole songs (stem cache) and the stems separated again (needs
   the separation model; a few minutes). Stand-ins, named in
   `<material>/README.txt`: sample files that are not mounted (synthetic
   sounds with the logged name), recipes replaced by newer versions (steps
   from the log, module states from the newest relative), the stems of the
   53-class model from the 4-stem model if `mega53.onnx` is missing. So the
   replay measures the way through the UI, not the sound of the result.

3. **One run in one window size**:

   ```bash
   OPS_DIR=<ops-folder> MATERIAL=<material> WORK=<scratch> \
   RUNS=<run-folders> RESULTS=<results> \
     tools/ui_replay/run.sh remix-1 1920x1080 8100
   ```

   `run.sh` starts a fresh unidaw instance (own port, copy of
   `<material>/config` — or of `BASE_CONFIG` — as `--config`,
   `--interface-sim --no-audio`, Flow UI of this checkout or `UI_FILE`),
   calls `replay.js` and ends the instance. The binary comes from `DAWD`
   (default: main build). Options for `replay.js`: `--limit N`,
   `--from SEQ`, `--only SEQ,SEQ,…` (only these ops through the UI, all
   others quickly via API — read ops and long jobs drop out; for the
   counter-check of single findings, before/after with `UI_FILE` on the old
   version). `NODE_PATH` must contain Playwright (default:
   `tests/node_modules`, installed by `tests/check_browser.sh`). `RESULTS`
   must not lie below a hidden folder: the folder dialog does not list those.

4. **Tables**: `python3 tools/ui_replay/report.py <RESULTS>` (Markdown).

## What counts as "through the UI"

`mode` in `records.jsonl`:

- `ui`: the whole op through the UI. `uiPartial`: the reachable part, what is
  missing stands in `partial`. `noUi`: no way, `reason`. `uiFailed`: the
  driver got stuck, the daemon refused the request, or the UI sent nothing —
  `error`. Share = `ui` / (these four); agent queries (`state`, `ping` …), ops
  the agent got an error for and the sub-ops of `applyRecipe` do not count.
- `replyOnly`: parameters that only shorten the reply of a read op (`limit`,
  `timeline: false`, `articulation: false`, `timbre: false`). The UI leaves
  them out and shows at least what the agent got — checked per op against the
  original reply (a `limit` that cut nothing off below what the UI shows).
  Such an op stays `ui`; `report.py` also gives the share without them.
- A custom colour goes through the system's colour dialog: like the file
  dialog it lies outside the browser and counts as `fileDialogs`.
- `check` says whether the result is the same (`differs` = the UI way left
  another state; the run goes on with the API result either way).

## What happens per op

- `replay.js`: reads the ops, forms steps (node in the tree: auto-node,
  branch, checkout; notes at the named node), rewrites paths and ids
  (project → results folder, material, config folder; node/module ids from
  the responses — nodes per project, modules per node, because sibling
  branches reuse the ids; a node the replay did not make stands for the one
  it is on), runs the
  UI route and then compares:
  - a command with the same parameters → "same request";
  - otherwise remember the state of the UI route, go back with `undo`, run
    the op via API, compare fingerprint → "same state" or "differs"
    (the run always continues with the API result);
  - plugin parameters are checked by `verify` separately (the fingerprint does not know them).
- `drivers.js`: UI route per op (selectors, click sequence, inputs) — since
  2026-10-30 for layout variant B (dock tabs, one plugin card with
  search and number field, reference + analysis on the right: reference choice, source
  mix/stems — stems of the agent under `<config>/stems/<reference>[ a-b][ scnet]/`
  become the stem source of the reference with the range shifted by a —,
  set range/grid once, menus Describe/Part/Make, Analyze in the panel);
  for the version before: `git show a7f074e:tools/ui_replay/drivers.js`. A
  track name in `track`/`insertTrack` becomes the track's index from the
  state (any case, like the backend) before the driver runs. No route →
  `NoUi(reason)` → API (marked). Missing parameters → `rec.partial`.
  Long jobs (stems, matchSound, tuneSound, classes, layers) get the
  original result from the log (shortcut, the feedback is checked).
  Write targets of the agent outside the project end up under
  `<results>/extern/` — the original runs stay untouched.
- `meter.js`: measures on the real DOM — clicks, double clicks, dragging, keys
  (free text separate), scrolling (mouse wheel notches of 100 px), mouse path,
  view changes, hover-only, targets < 24 px, covered targets, file dialogs,
  prompts. Dragging like a hand: whole pixels; zoom the timeline out until the
  path fits, zoom in to drop; `drag` can hold keys
  (`modifiers`, counted like with `click`).
- Clip position (since 2026-10-30, `drivers.js`): target on a grid (bar,
  1/4, 1/8, 1/16; `gridOf` takes the coarsest) → drag with snapping (zoom
  only until the UI snaps to this grid — `CLIP_SNAP_PX` per step),
  `duplicateClip` to a place via Ctrl + drag; target in between → fields in the
  clip popover (Start s, Length s, Copy at s), the left edge with Shift
  (free, ≥ 100 px/s). `startBeat` counts as in the backend from the section.
  Clip names without the mark "+N" in front (otherwise "drag handle gone").
- Since 2026-10-30 without mode switch: no click on Collect/Select/
  Process any more (`ensureProject` only checks the open project);
  `favoriteClip` via the star in the clip popover, `favoriteSection` via the
  star on the section.
- Since 2026-10-30 buttons without hover: clip buttons after a click on the clip
  (selection, point in the visible part from the left — on the right the
  sticky bar appears) instead of hover, without a route to the clip end; `HOVER_CLIPS=1` =
  old route. Node buttons via "⋯" if it exists (older UI: hover).
- Since 2026-10-31 export free: tail as number, target via the field "File"
  (relative to the project, without extension; stems/batch: the folder), batch nodes
  via "Pick nodes…". Double click to edit a MIDI clip at a
  free spot (not on the button bar); `addMidiClip` at the start of a
  section via click on the section; elsewhere via the ruler cursor, which
  snaps to the clip grid of the zoom (off the grid: the field "Start s").
- Since 2026-12-22 the UI has a way for these parameters, the drivers use
  it (`ui` instead of `partial`/`noUi`): `addMidiFromAudio`
  insertTrack/minPitch/maxPitch, `findSamples` oneShot/category,
  `saveRecipe` notes/modules/track, `findPresets` over all plugins with
  class, `setModifier` phase, `detectTempo` of a track or the song and
  detail, `setSamples` name/root/start/length/pan, `warpClip` markers/mode,
  `findRepeats` stems (once they are loaded for the reference),
  `tuneSound` seconds/params, `matchSound` candidates, `addMidiClip` at any
  start, also behind the end of the song (field "Start s").

- Since 2026-12-22 for today's UI: nodes by `data-node`, folders and tracks by
  `data-name`, clip buttons act 250 ms after the click, a click on a track
  header also opens the track window (closed with Esc), module cards in the
  Routing tab or the track window; piano roll with a grid all notes fit, else
  Grid off and zoomed in, note lengths by the right edge, notes drawn right to
  left; stems by a click on the source (the reference list of the project
  keeps them); your side of Voice/Drums from a file (File…); automation curves
  replaced with Clear and new points; dB of a sample behind ⚙; searches
  without a module, a sampler or a song in the palette (Ctrl+K).

## Counter-check of the UI errors (`fehler_check.sh`)

`tools/ui_replay/fehler_check.sh <port>` starts its own instance (fresh
`--config`, song in tmpfs), builds a small song via API (audio track with
warped clip, markers at start and end, plugin, MIDI track with 4OSC, a
clip with a copy at the same spot) and operates the UI like a hand: track
and module names via double click (10 tries), names with space/R/M,
Voice/Drums/Match/Tune/Apply after a click on the MIDI or audio track
header (requests intercepted, nothing computed), dragging at the edges of the warped
clip (top/middle/bottom), choosing the covered clip, trimming and copying (⧉);
first the dock height (checks "D": drag the edge, reload, limits,
collapse via tab, double click), at the end placing clips exactly (checks "C":
snapping when moving and at both edges, Shift free, Ctrl copy,
fields Start/Length/Copy at, popover in view at 560 px height, clip under
two neighbours, drag a copy of a covered clip; grid per zoom with
label, fields with "bar 3.2" across two sections with own tempo/time signature,
unreadable input), then without mode switch (checks "M": all
buttons there, star in the clip popover and on the section, record in the
process node with tooltip after auto-branch, `record` intercepted), at the very
end buttons without hover (checks "K": long clip selected, mouse away —
bar in view, ⧉ via click; current node with ✎, "⋯" on the others,
click opens, click next to it closes; track header frozen, in a group
and group header without section, all ≥ 24 px), then the piano roll
(checks "P": pitch range 0–127 with start around C4 or from 36 on "Drums",
create notes 36–96 with velocity from the field and name "Kick A",
drag the velocity lane and set it exactly via field, section with 48 s; with
`--shots` images `piano-*-<BxH>.png`), then the export (checks "E", render
ops intercepted: tail 1.5 s, field "File" relative to the project and empty,
batch "Pick nodes…" and folder, popover in view), last without project
(checks "R": start panel next to reference + analysis, Load to
`<config>/references/`, tempo and Analyze run, project buttons off, the
project opened afterwards takes over the reference). Output per
check ok/FEHLT with number; exit 1 if one is missing. `UI_FILE=<old flow.html>`
shows the state before — as a copy next to a link `vendor` →
`dawd/ui/vendor` (unidaw serves `/vendor/` from the folder of the UI file;
if it is missing, the folder dialog sits unstyled under the page and D/M
fail — so the script stops first with exit 2 and the `ln -s` to run).

One run per port: a second run on the same port waits (lock
`/tmp/dawd-fehler-check-<port>.lock`, up to 20 min) until the first one
is done. Before, it deleted the working folder of the first one with its media files — the clips
showed "⚠", and from F6 on the check aborted. If a foreign
server already answers on the port, the script ends with exit 3.

The recording of the commands (`page.route`) forwards every request without a
time limit, like `fetch()` in the browser. With the Playwright default
(30 s) a poll (`inputLevel`) behind a long command aborted the whole run
with `TimeoutError` under load. If forwarding fails anyway,
`route.fetch <op>: …` appears in the output, and the page sees a network error.

## Space

A run needs up to 2 GB (the UI uploads every inserted file and every
reference to `media/`; warps and renders come on top). Best put `RESULTS`
on a tmpfs and afterwards keep only `records.jsonl`, `replay.log`,
`shots/`, tree and edits (without `media`, `stems*`, `renders`,
`exports`, `extern`, `*.wav`). On 2026-10-29 `/` ran full that way.

## Limits

- The operating system's file dialog and the color dialog each count as one
  "file dialog" (`fileDialogs`), not as clicks.
- Memory load is a heuristic: a typed number with decimals (or
  ≥ 3 digits) that was earlier in a response of a read op.
- Results: `<RESULTS>/<run>-<BxH>/records.jsonl`, `shots/`,
  `replay.log`, `events.jsonl` of the instance.
- Without the original run folder (`--orig` is only the logged path) the labels
  of the tree fall back to `#<id>`.
- `separateStems`: the UI takes the four stems of the whole reference into its
  cache; the agent's folder is filled from the material afterwards, stems of
  the replay's own renders are separated for real (about 9 GB of memory: it
  waits for the heavy lock of `tests/run.sh` and for 11 GB available).

## Dock/reference concept (evaluation and sketches)

- `konzept.py <RESULTS> [--model mess.json]`: element groups and areas
  per control, notches per area, work sets per kind of step,
  reference ranges; with `--model` the same op sequence against the geometry of the
  sketches (tab switches, menus, scrolling, covered, result in view).
- `skizze_mess.js <out.json>`: measures the static sketches in
  `docs/ui-konzept/` (Playwright) and takes the screenshots.
- Result and method: `docs/ui-konzept-dock-referenz.md`.
