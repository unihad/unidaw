# Concept: layout and view model of the Flow UI (v0.3)

As of 2026-12-06 · decision
[2026-12-06-ui-layout-and-view-model](decisions/2026-12-06-ui-layout-and-view-model.md).
Nothing in `dawd/ui/flow.html` changes with this document; the features
of release 0.3 build on it.

## In short

- **A view is a JSON file**: which components are visible, where and how
  large, in which browser window. Components a view does not list are
  simply not there — minimal views are views with few entries.
- **Components are the existing DOM blocks of `flow.html`**, registered
  in one table (`COMPONENTS`) next to the code. The layout only moves
  these blocks into areas. A hidden component stays in the page, parked
  and invisible — every `$('#id')` of today's 12,600 lines keeps working,
  guide targets too.
- **Layout = tree of splits and tab stacks** (rows/columns with sizes in
  percent, leaves are tab stacks of components) plus floating panels.
  Today's layout is the first built-in view "Arrange"; nobody loses their
  setup.
- **Popovers float**: drag by the head, always inside the window, scroll
  when too small; a moved popover opens at its remembered spot.
- **Pop-out window = the same page with another layout** (`/ui?window=<id>`):
  each window polls the backend itself, the selection (track, section,
  clip, cursor, zoom) goes between the windows over a `BroadcastChannel`.
  No DOM is moved between windows.
- **Storage**: built-in views in `dawd/views/` (bundled, read-only),
  own views in `<config>/views/<name>.json` through five ops
  (`listViews`, `getView`, `saveView`, `renameView`, `deleteView`). The working copy
  (unsaved changes, active view) lives in the browser.
- **Layout changes are not song changes**: no version, no node action,
  no song undo. Ctrl+Z stays with the song; the layout has "Reset view"
  and an Undo button in the status line after closing a component.

## 1 Today

`flow.html` (one file, no framework, no build step; `ARCHITECTURE.md`,
layer 5) has a fixed grid:

```
┌ #topbar ── brand · tree · project · transport · rec · … · iface · audio · side · guides · about · export ┐
├ #treePane ┬ #splitter ┬ #work ───────────────────────────────────────────┬ #side ───────────┤
│ Song tree │           │ #linearPane: ruler, sections, tracks, playhead    │ #videoStrip      │
│           │           │                                                   │ #refStrip        │
│           │           ├ #dock: #ifaceStrip · #audioStrip · tabs ──────────┤ #analysis        │
│           │           │ Routing | Mixer | Notes | Recipes                  │                  │
├───────────┴───────────┴───────────────────────────────────────────────────┴──────────────────┤
└ #statusbar ─────────────────────────────────────────────────────────────────────────────────────┘
```

- Layout state is spread over localStorage keys: `dawd.sideW`,
  `dawd.noside`, `dawd.noright`, `dawd.dockH`, `dawd.dockTab`,
  `dawd.dockFolded`. Other keys are not layout (`dawd.followPlay`,
  `dawd.pps`, `dawd.quantize`, export settings, reference per project,
  recent projects) and stay as they are.
- `applyNodeUi()` sets all visibilities in one place (binding rule).
- Data comes by polling: `treeState`/`state` on version change,
  `position` ~120 ms, `levels` 100 ms, `inputLevel` 150 ms, interface
  meters 80 ms, `/progress` 1 s. Changes from outside are drawn at once
  (decision 2026-10-31).
- Floating things today: seven anchored popovers (tempo, clip,
  instrument, colour swatches, export, audio settings, recipe; classes
  `.tempopop` and `.swatches`), three `wa-dialog` (project folder, guides, about),
  the stem dialog `.stemdlg`, menus `.menuwrap` in the reference panel,
  plus fixed bars (`#busy`, `#abBar`, `#rebuiltBar`, `#guideBox`).
  None of them can be moved; a popover near the edge can leave the
  window at 1366×768.

## 2 Terms

The word "section" already means a time range of the song (decision
2026-10-24). The layout therefore uses other words, in code and in the
UI:

| Term | Meaning | In the UI |
|---|---|---|
| **Component** | One content block with a job: Mixer, Timeline, Analysis … | its title in the tab |
| **Area** | A place in the layout that holds one or more components as tabs | tab row with the titles |
| **Split** | Divides space into rows or columns, with a drag handle between | the handle |
| **Floating panel** | A component above the layout, movable, resizable | head with title |
| **Popover** | Short-lived form at a control (tempo, clip, export …) | head with title |
| **Window** | A browser window of the view: `main` or a pop-out | — |
| **View** | Everything above, saved under a name | view menu in the top bar |

## 3 Component model

### 3.1 The table

One table at the top of the script, like the op registry in the
backend: one entry per component, no classes, no framework.

```js
const COMPONENTS = {
  timeline: { title: 'Timeline', root: '#linearPane', needs: 'project', min: [320, 160],
              polls: ['position'], onShow: () => renderLinear (lastState) },
  mixer:    { title: 'Mixer', root: '#mixerPane', needs: 'project', min: [260, 140],
              polls: ['levels'], onShow: () => renderRouting () },
  analysis: { title: 'Analysis', root: '#analysis', min: [240, 160] },
  // …
};
```

| Field | Meaning |
|---|---|
| `title` | English, user-facing (tab, "Add component" list, search) |
| `root` | CSS selector of the existing DOM block; the layout moves exactly this node |
| `needs` | `project` = only with an open project (otherwise the area shows "Open a project"); empty = always |
| `min` | smallest width and height in px; the split handle stops there |
| `single` | default `true`: at most once per window |
| `polls` | which polls run only while the component is visible (`position`, `levels`, `inputLevel`, `iface`) |
| `onShow` / `onHide` | draw when it becomes visible, stop timers when it goes |
| `onResize` | redraw canvases after a size change (timeline, piano roll, analyzers) |

Rules:

- **Parking instead of building**: on start all component roots stay in
  the DOM. The layout moves visible roots into their area and hidden
  ones into `#parking` (`display: none`). Moving a node keeps its event
  handlers; ids stay unique, because each component exists once per
  window.
- **`applyNodeUi()` stays the one place for visibilities.** It asks
  `shown('mixer')` instead of reading `dockTab`; the layout code only
  places nodes and never touches visibilities inside a component.
- **A new feature with UI** = an entry in `COMPONENTS` (plus its DOM
  block in `flow.html`) and its id in `components` of
  `ops/UiComments.cpp` (comments on the UI). That is how chat, live analyzers, spectrogram,
  3D view and harmony view of release 0.3 come in.
- **Polls follow visibility**: a poll with no visible component that
  needs it does not run. Exception: `position` and `levels` for the top
  bar (time display, main meter) run in the main window always.

### 3.2 Which parts of `flow.html` become components

| Component id | Root today | Title | Note |
|---|---|---|---|
| `tree` | `#treePane` | Song tree | |
| `timeline` | `#linearPane` | Timeline | ruler, sections, tracks, lanes |
| `input` | `#audioStrip` | Input | gain and input meter |
| `monitor` | `#ifaceStrip` | Monitor mix | only with an audio interface; replaces the toggle `#ifaceBtn` |
| `routing` | `#processStrip` (mode Simple/Complex) | Routing | chains and plugin card |
| `mixer` | `#processStrip` (mode Mixer) | Mixer | see 3.3 |
| `notes` | `#midiStrip` | Notes | piano roll, velocity, controllers |
| `recipes` | `#recipeStrip` | Recipes | |
| `video` | `#videoStrip` | Video | |
| `reference` | `#refStrip` | Reference | |
| `analysis` | `#analysis` | Analysis | result list |
| new | — | Chat, Agent changes, Spectrum, Goniometer, Loudness, Spectrogram, 3D spectrogram, Harmony | own blocks of the release 0.3 features |

Not components (fixed frame of every window):

- **Top bar** (`#topbar`): fixed. A view chooses which **groups** it
  shows: `transport` (play, follow, loop, automation record, undo/redo,
  time, meter, LUFS), `record` (record, monitor, insert), `project`,
  `export`, `settings` (monitor mix, settings), `help` (comment on the UI,
  guides, about).
  The view menu and the search field are always there — the way back
  from a minimal view. On the right the groups Settings, View (side
  panel, view menu), Help and Export stand apart with a line before each,
  their buttons with a label; a narrow window drops the labels first
  (2026-12-09).
  In a narrow window (phone) what does not fit folds into a ⋯ menu at
  the right end, the least needed first (About, Guides, Comment, Audio, monitor
  mix, meter, insert, monitor, automation record, follow, loop,
  undo/redo, export); play, time, record, project, the view menu and the
  panel buttons always stay (2026-12-08).
- **Status line** (`#statusbar`, with the progress of a long command
  `#busy` since 2026-12-09 — before, it lay over the transport),
  `#rebuiltBar`, `#guideBox`, `#abBar`: fixed overlays, in every window.
- **Seed panel** (`#seedPanel`): without a project the main window shows
  it in the largest area; components with `needs: 'project'` show a
  short "Open a project" line.

### 3.3 Routing and Mixer

Both are drawn today into the same `#routing` by `renderRouting()`,
switched by `routingMode`. The first build keeps that: `routing` and
`mixer` share the root, so a view can show one of them per window (in
the same area as tabs, like today). Showing both side by side needs a
second root and a `renderRouting(container, mode)` with a target — a
step of its own, after the layout works.

## 4 Layout model

### 4.1 The tree

```
window
 └ layout: split (row | column) with sizes in percent
      ├ split …                      (nested at will)
      └ area: tabs [component ids], active
 └ floating: [{ component, x, y, w, h }]
 └ topbar: [groups]
```

- Sizes in percent of the parent, not px: a view saved on 1920×1080
  opens on 1366×768 with the same proportions; `min` of the components
  wins if space is short (the largest neighbour gives).
- An area with one component shows no tab row, only a slim head with
  the title and the menu `⋯` (Float, Move to new window, Close).
- An empty area disappears; its split closes up.

### 4.2 Arranging (direct manipulation)

- **Drag a tab** (or the head of a single component): drop zones light
  up on the area under the pointer — left, right, top, bottom (new split)
  and middle (into its tab row). Outside every area = floating panel.
- **Drag a split handle**: resize (today's `#splitter` and `#dockEdge`
  become such handles). Double click: back to the size of the view.
- **Add**: top bar → view menu → "Add component ▸" lists the components
  this window does not show; the click puts it as a tab into the largest
  area (then drag it where you want it).
- **Close**: `⋯` → Close, or middle click on the tab. The status line
  says "Mixer closed" with an Undo button (existing pattern of the status
  line with an action).
- **Collapse** an area (today's dock fold): click on the active tab,
  like now.

```
Dragging the tab "Mixer" over the timeline area:

┌──────────────────────────────────────────────┐
│ Timeline                                     │
│        ┌──────────────────────────────┐      │
│ ░░░░░░ │                              │ ░░░░ │   ░ = drop zones
│ ░left░ │       middle: as a tab       │ right│
│ ░░░░░░ │                              │ ░░░░ │
│        └──────────────────────────────┘      │
│ ░░░░░░░░░░░░░░░ bottom ░░░░░░░░░░░░░░░░░░░░░ │
└──────────────────────────────────────────────┘
```

### 4.3 Floating panels and popovers

One behaviour for everything that opens above the page:

- Head with title (and × for popovers): drag moves it.
- Always fully inside the window: on open, on resizing the window, and
  while dragging (clamped to the viewport). Taller than the window =
  `max-height` and the body scrolls.
- Popovers open at their control (as today) until the user moves one;
  then that kind (`clip`, `tempo`, `export` …) opens at the remembered
  spot. The spot is saved in the view (`popovers`), so a two-screen view
  can put the export dialog elsewhere than a laptop view.
- A floating component (not a popover) can also be resized at its
  corner.
- The three `wa-dialog` (project folder, guides, about) stay modal and
  centred; they get the same limit to the window and scroll.
- Long-lived dialogs that you keep next to your work (audio settings,
  export) can become components later; the model allows it, release 0.3
  does not need it.

### 4.4 Pop-out windows (several screens)

Decided before this concept: several screens through pop-out browser
windows, synchronous, saved in the view — no desktop shell.

**Approach: every window is the same page.** `⋯ → Move to new window`
opens `/ui?window=w2` with `window.open`. The new page loads `flow.html`
completely, reads the working copy of the view from the browser and
builds only the layout of `w2`. It has its own polls, its own DOM, its
own ids — nothing moves between documents.

Why not move the DOM into the pop-out:

- The inline handlers (`onclick="doPlay()"`) and `$()` look up names in
  the window of the document they are in; in the pop-out they would find
  nothing.
- CSS, Web Awesome components and canvases would have to be copied and
  re-initialised.
- If the main window reloads, the pop-out would be dead.

Synchronisation:

| What | How |
|---|---|
| Song state (tracks, clips, mix, tree) | each window polls the backend; the version poll already redraws on any change from outside — a change from another window is a change from outside |
| Playhead, levels | each window polls what its visible components need (`polls`) |
| Selection and view position: selected track, section, clip, cursor, zoom (`pps`), follow | `BroadcastChannel('unidaw-ui-<port>')`: a window that changes it sends `{type: 'select', …}`, the others apply it |
| Layout: which window shows what, size and position of the window | the window that changes it writes the working copy and sends `{type: 'layout'}`; on `resize`/move a pop-out reports its bounds |
| A component moved back | pop-out sends `{type: 'dock', component}`, main puts it into its largest area, the pop-out closes when empty |

Rules:

- A component is in exactly one window. "Move to new window" removes it
  from the source window.
- The main window owns the view. Closing a pop-out puts its components
  back into the main window — unless the whole page is closed (the
  pop-out is then saved as open and comes back with the view).
- Opening a view with pop-outs: browsers allow a window only after a
  click. The main window therefore shows a bar "This view uses 2 more
  windows — Open" (one click per window if the browser demands it); to
  verify while building the pop-out feature.
- Screen position: where the browser offers the Window Management API
  (screen list with permission), the view stores the screen (label and
  bounds) and puts the window there; otherwise only size and position
  relative to the main screen. Which browsers allow what is checked
  while building; the format stores both.
- Keyboard shortcuts (space, R, L, Ctrl+Z) work in every window — they
  go to the backend anyway.
- Guides: the guide box shows in the window that holds the target; if no
  window holds it, it says so and offers "Show <component>" (see 6).

## 5 Views

### 5.1 Format

```json
{
  "format": "unidaw-view",
  "version": 1,
  "title": "Mix",
  "description": "Mixer large, timeline small, meters on the right.",
  "color": "blue",
  "windows": [
    {
      "id": "main",
      "topbar": ["project", "transport", "record", "export", "settings", "help"],
      "layout": { "split": "column", "sizes": [35, 65], "children": [
        { "tabs": ["timeline"] },
        { "split": "row", "sizes": [75, 25], "children": [
          { "tabs": ["mixer", "routing"], "active": "mixer" },
          { "tabs": ["loudness", "spectrum"], "active": "loudness" }
        ] }
      ] },
      "floating": [],
      "popovers": { "export": { "x": 0.62, "y": 0.18 } }
    },
    {
      "id": "w2",
      "bounds": { "x": 1920, "y": 0, "w": 1280, "h": 1000 },
      "screen": { "label": "Screen 2", "x": 1920, "y": 0, "w": 2560, "h": 1440 },
      "layout": { "tabs": ["spectrogram"] }
    }
  ],
  "components": { "spectrum": { "source": "main" } }
}
```

- `format`/`version`: so a later format can migrate (like `tree.json`).
- `title` and `description`: English, user-facing; the file name is the
  address (`[a-z0-9-]`, like test projects and guides).
- `color`: colour scheme of the view, one of a fixed set (`violet`,
  `blue`, `teal`, `green`, `amber`, `rose`; missing = `violet`). All
  windows of the view show it: accent, a light tint of the surfaces and
  a stripe on top of the top bar (decision
  [2026-12-08-colour-scheme-per-view](decisions/2026-12-08-colour-scheme-per-view.md)).
- `popovers`, floating `x`/`y`: fractions of the window (0…1), not px.
- `bounds`/`screen` only for pop-outs, both optional (4.4).
- `components`: settings per component that belong to the view (which
  source an analyzer shows, mixer narrow/wide). Song data never goes
  here.
- Unknown component ids are skipped with a line in the status bar (a
  view from a newer build, a removed component) — the view still opens.

### 5.2 Storage and ops

| What | Where | Who writes |
|---|---|---|
| Built-in views | `dawd/views/<name>.json`, bundled resource next to `guides/` and `test-projects/` (`resourceDir ("views")`) | the repo, read-only at run time |
| Own views | `<config>/views/<name>.json` | ops `saveView`, `renameView`, `deleteView` |
| Working copy: active view, unsaved changes, open pop-outs | browser, localStorage `unidaw.view` | the page itself, on every layout change |

Ops (family `session`, no guard, work without a project, no version, no
node action, no undo — like `oscSettings` and `midiSync`):

| Op | Parameters | Reply |
|---|---|---|
| `listViews` | — | `views: [{name, title, description, color, builtIn, updated}]`, built-in first |
| `getView` | `name` | `view` (the JSON) |
| `saveView` | `name`, `view` | `name`; error for a built-in name ("built-in view — save it under another name") and an invalid view |
| `renameView` | `name`, `to` | error for built-in names and if `to` exists |
| `deleteView` | `name` | error for built-in names |

Why not localStorage only: views must survive a new browser profile,
reach agents (a chat can open "Mix" for you later) and ship built-in
ones as files. Why not per project: a layout is the workplace, not a
part of the song — the same as the plugin window positions are not part
of the edit.

Why the working copy stays in the browser: dragging a split handle
would otherwise write a file ten times a second, and two browsers on
two machines would overwrite each other's unsaved layout.

### 5.3 Using views

```
Top bar:  [≡ Mix • ▾]        (• = unsaved changes)
           ├ Arrange   (built-in)
           ├ Mix       (built-in)  ✓
           ├ Analyze   (built-in)
           ├ Record    (built-in)
           ├ My vocal edit
           ├ ──────────
           ├ Save                Ctrl+Shift+S
           ├ Save as…
           ├ Rename… / Delete…   (own views only)
           ├ Reset to saved
           └ Add component ▸
```

- Switching keeps the working copy of the old view (back = as you left
  it) until "Reset to saved".
- A built-in view can be changed freely; "Save" then asks for a name
  and saves a copy (built-ins are never overwritten).
- First start after the update: the old localStorage keys (`dawd.sideW`,
  `dawd.noside`, `dawd.noright`, `dawd.dockH`, `dawd.dockTab`,
  `dawd.dockFolded`) become the working copy of "Arrange", then they are
  deleted.

### 5.4 Built-in views (proposal)

Sketches at 1920×1080. "Arrange" is today's layout.

```
Arrange                                        Mix
┌──────┬──────────────────────┬──────────┐     ┌────────────────────────────────────────┐
│ Tree │ Timeline             │ Video    │     │ Timeline (small)                       │
│      │                      │ Reference│     ├──────────────────────────────┬─────────┤
│      ├──────────────────────┤          │     │ Mixer | Routing              │Loudness │
│      │ Input                │ Analysis │     │                              │Spectrum │
│      │ Routing|Mixer|Notes|…│          │     │                              │Gonio    │
└──────┴──────────────────────┴──────────┘     └──────────────────────────────┴─────────┘

Analyze                                        Record (minimal)
┌──────────────────────┬─────────────────┐     ┌────────────────────────────────────────┐
│ Timeline             │ Reference       │     │ top bar: transport + record only       │
├──────────────────────┤                 │     ├────────────────────────────────────────┤
│ Spectrogram|Harmony  │ Analysis        │     │ Timeline                               │
│                      │                 │     ├──────────────────┬─────────────────────┤
└──────────────────────┴─────────────────┘     │ Input            │ Monitor mix         │
                                               └──────────────────┴─────────────────────┘
Produce with the agent
┌──────┬──────────────────────┬──────────┐
│ Tree │ Timeline             │ Chat     │
│      ├──────────────────────┤          │
│      │ Agent changes|Mixer  │          │
└──────┴──────────────────────┴──────────┘
```

Two screens (example of a saved pop-out):

```
Screen 1 (main window)                  Screen 2 (pop-out w2)
┌──────┬────────────────────────┐       ┌────────────────────────┐
│ Tree │ Timeline               │       │ Mixer                  │
│      │                        │       │                        │
│      ├────────────────────────┤       ├────────────────────────┤
│      │ Notes                  │       │ Spectrogram            │
└──────┴────────────────────────┘       └────────────────────────┘
```

"Analyze" and "Produce with the agent" need the components of the
visualisation and chat features; they ship when those exist. "Arrange",
"Mix" (with the components that exist then) and "Record" can ship with
the view feature itself.

## 6 Guides, tests, checklist

- **Guides**: targets stay CSS selectors in `flow.html` — the DOM is
  still there, `guide_flow` stays valid. New: if the target sits in a
  component the current view does not show, the guide box offers
  "Show <title>"; the click adds the component as a floating panel (the
  same as "Add component"). The existing `open` steps (button that opens
  a panel) keep working for tabs.
- **Tests**: the ops through the API in the suite (save, list, rename,
  delete, built-in protection, invalid view, survives a restart); the
  layout in headless Chromium (playwright, as in other UI tests): drag a
  tab to a drop zone, close and Undo, collapse, popover clamped at
  1366×768, view switch, two windows synchronising the selected track.
- **`docs/ui-checklist.md`** gets checks with the first build: every
  component reachable through "Add component", the view menu visible in
  every view, popovers fully in the window at 1366×768, a closed
  component comes back with Undo.

## 7 Build order

Each step is usable on its own; the order follows the dependencies.

1. **Component table and parking** — `COMPONENTS`, `#parking`, today's
   layout as the built-in "Arrange", migration of the old keys,
   `applyNodeUi()` asks `shown()`. No visible change.
2. **Arranging** — splits and areas from the view, drag tabs with drop
   zones, resize, close with Undo, add.
3. **Views** — the five ops, `dawd/views/`, the view
   menu, working copy.
4. **Floating** — drag and clamp for all popovers and floating panels,
   remembered spots in the view.
5. **Pop-out windows** — `/ui?window=`, `BroadcastChannel`, bounds and
   screen in the view.
6. **Built-in views** — Arrange, Mix, Record; Analyze and Produce once
   their components exist.

State 2026-12-06: steps 1 and 2 are built (`ARCHITECTURE.md`, layer 5;
test `layout_flow`). What the build added to this concept:

- A size in `sizes` may be `"auto"`: the area takes the natural height of
  its content (the input strip, the video and reference panels of
  "Arrange"); dragging its handle turns it into a percentage.
- The window has `collapsed: ["start", "end"]`: `#sideBtn` and
  `#rightBtn` hide the parts of the top row before / after the area with
  the timeline (on the phone they show them — only the main column is
  there). The old keys `dawd.noside`/`dawd.noright` become it.
- `dawd.iface` (monitor mix open) was a layout key as well and is
  migrated; the switch `#ifaceBtn` adds the component above the input or
  closes it.
- Until the view menu (step 3) exists, a Layout menu (`#layoutBtn`) holds
  "Add component" and "Reset layout"; the view menu takes both over.

Step 4 is built for popovers, menus, dialogs and the plugin card
(`floatPop`, `floatDialog`, `floatCard`; test `popover_flow`). What it
added:

- Menus (`.menuwrap .menu`) float like popovers (kind
  `menu:<button id>`), the three `wa-dialog` too (`dialog:<id>`): drag by
  the title, open at the spot, centred again on a double click — they
  stay modal.
- The plugin card is the first floating panel: dragging its head lifts
  it out of the Routing panel (kind `plugincard`), ⇲ docks it back. It
  stays a child of `#routing`, so it hides with that panel.
- A double click on any head forgets the spot of its kind; Reset layout
  forgets all spots (Undo in the status line).
- Until the view ops (step 3) exist, `popovers` lives only in the working
  copy `unidaw.view`.
- Components float as panels (built 2026-12-07, test
  `floating_panel_flow`): a tab or head dropped outside every area — in
  practice the top bar, the status line, another floating panel or
  outside the window, since the areas fill the rest — or ⧉ in the area
  head (the "Float" of the `⋯` menu in 4.1, as a button of its own until
  that menu exists). The head moves it, the corner resizes it, both stay
  below the top bar. Docking: the head dropped onto the head (tab row) of
  an area makes it a tab there — not the edge zones, otherwise every move
  over the layout would dock it; ⇲ docks it into the largest area.
  Routing and Mixer float together as one panel with both tabs (shared
  root, 3.3); `floating[].component` names the one it shows. `w`/`h` are
  fractions of the window like `x`/`y`. The last component of the tree
  cannot float (an empty tree has no place for the start panel).
- Guides: "Show <title>" for a target in a closed component is not built
  yet; actions of the UI that need a component (clip editing → Notes,
  plugin card → Routing, "Find a recipe" → Recipes) bring it back.

Step 3 is built (`ARCHITECTURE.md`, layer 5; test `views_flow`). What it
added:

- The View menu is the former Layout menu (`#layoutBtn`): the button shows
  the title of the active view and a dot for unsaved changes; "Reset
  layout" became "Reset to saved".
- `renameView` also takes `title` (the name the user reads); the UI makes
  the file name from the title.
- Built in so far: only "Arrange" (`dawd/views/arrange.json`, the tree
  17 %, the right column 23 % of the width). Mix, Record and the others
  come with step 6.
- `topbar` (groups of the top bar per view) was not built yet in this
  step; it came on 2026-12-09 (see below).

State 2026-12-08: step 6 is built. Built in: Arrange, Mix, Analyze,
Record and Produce with the agent (`dawd/views/`, sorted by the field
`order`). What changed against 5.4:

- Mix is a row (timeline over the Mixer, Loudness/Spectrum/Goniometer
  in a column on the right), so the phone shows the main column alone.
- Analyze uses the components that exist: Spectrum, Loudness and
  Spectrum 3D below the timeline instead of Spectrogram/Harmony.
- Record stacks the monitor mix and the input under the timeline (two
  strips of natural height side by side would show only their heads).
- Produce with the agent has Mixer, Routing and Notes below the timeline;
  "Agent changes" does not exist yet.

State 2026-12-09: `topbar` is built. A window `main` of a view may
carry `topbar: [groups]` (3.1; missing = all, `saveView` refuses other
names). The built-in Record view shows only `transport` and `record`.
What a view leaves out is not gone: its controls are entries of the ⋯
menu at the right end of the bar (like in a narrow window), so the audio
settings stay reachable while recording and a guide step on a hidden
control lights ⋯. The View menu has "Top bar of this view" with a toggle
per group (an unsaved change; Save keeps it). Pop-out windows keep the
whole bar.

## 8 Limits and open points

- Routing and Mixer side by side need a second root (3.3).
- Each pop-out adds its own polls; the `polls` field limits them to what
  is visible. Measure with three windows while building step 5.
- How many windows a browser opens after one click, and whether the
  screen can be chosen, depends on the browser; step 5 checks it and
  documents the result in `ARCHITECTURE.md`.
- An agent switching the view (chat: "show me the mix") needs the active
  view in the daemon, the way guides keep their state there. Not part of
  this model; it can be added as an op without changing the format.
