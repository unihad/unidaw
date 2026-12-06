# Flow UI: components in a layout tree, views as JSON files

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-06
- **Basis:** concept [`docs/ui-konzept-v0-3.md`](../ui-konzept-v0-3.md)
- **Extends:** [2026-10-29-ui-seitenleiste-referenz](2026-10-29-ui-seitenleiste-referenz.md)
  — its layout becomes the built-in view "Arrange".

## Context

Release 0.3 is about the UI for human users: everyone arranges the parts
of the UI the way they work, saves the arrangement as a view, keeps
features out of a view for minimal setups, moves popovers where they are
needed and spreads views over several screens. Several screens were
already decided as pop-out browser windows, synchronous, saved in the
view, without a desktop shell.

Today `flow.html` has a fixed grid (song tree, timeline with dock,
right column) with its sizes in six localStorage keys, and 12,600 lines
of code that address their DOM by id.

## Decision

1. **Components are the existing DOM blocks**, registered in one table
   `COMPONENTS` in `flow.html` (title, root selector, `needs`, minimum
   size, polls, `onShow`/`onHide`/`onResize`). The layout moves the root
   nodes; hidden components stay parked in the page. `applyNodeUi()`
   stays the one place for visibilities and asks the layout what is
   shown. A new feature with UI adds an entry to the table.
2. **The layout is a tree** of splits (row/column, sizes in percent) with
   tab stacks of components as leaves, plus floating panels. The top
   bar and the status line are a fixed frame; a view picks the groups of
   the top bar, the view menu always stays.
3. **Popovers and floating panels** can be dragged by their head, stay
   inside the window and scroll when too small; a moved popover kind
   opens at its remembered spot, saved in the view.
4. **A pop-out window is the same page with another layout**
   (`/ui?window=<id>`): own polls, own DOM. Selection and view position
   go between the windows over a `BroadcastChannel`; song state comes
   from the backend as in every window.
5. **A view is a JSON file** (`format: "unidaw-view"`, `version: 1`,
   `title`, `description`, `windows[]` with `topbar`, `layout`,
   `floating`, `popovers`, for pop-outs `bounds`/`screen`, plus
   `components` settings). Built-in views ship in `dawd/views/` and are
   read-only; own views live in `<config>/views/<name>.json` through
   the ops `listViews`, `getView`, `saveView`, `renameView`,
   `deleteView` (no guard, no version, no node action, no undo). The
   working copy (active view, unsaved changes, open pop-outs) stays in
   the browser.
6. **Layout changes are not song changes**: Ctrl+Z stays with the song;
   the layout has "Reset to saved" and an Undo button in the status line
   after closing a component.
7. In code and UI the parts are called component, area, split, floating
   panel, popover, window and view — "section" stays the time range of
   the song.

Rejected:

- Moving DOM nodes into the pop-out window: inline handlers and `$()`
  resolve in the wrong window, CSS and Web Awesome would need copying,
  a reload of the main window would kill the pop-out.
- Rebuilding the UI with a framework or a docking library: the UI stays
  without framework and build step (layer 5 in `ARCHITECTURE.md`).
- Views only in localStorage: lost with the browser profile, out of
  reach for agents, no built-in files.
- Views per project: a layout is the workplace, not part of the song.

## Consequences

- The first build changes nothing visible: table, parking and today's
  layout as "Arrange"; the six old localStorage keys become its working
  copy once.
- Routing and Mixer share one root at first; side by side needs a
  second one.
- Each pop-out window polls on its own; the `polls` field limits that to
  visible components.
- Guides keep their selectors; a target in a component that is not
  shown gets "Show <title>" in the guide box.
- `docs/ui-checklist.md` gets the checks for components, view menu and
  popovers with the first build.
