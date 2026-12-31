# Flow UI without the Collect/Select/Process mode switch

- **Status:** implemented (2026-10-30)
- **Date:** 2026-10-30

## Context

Since variant B ([2026-10-29-ui-seitenleiste-referenz](2026-10-29-ui-seitenleiste-referenz.md))
the switch `#modeSeg` (Collect · Select · Process) only controls
visibilities in the timeline (`nodeModes()` in `dawd/ui/flow.html`); the
dock tabs no longer depend on it:

- Collect: Record/Monitor/Insert at the top, arm button per track.
- Select: star (favorite) on clips and sections — only here.
- Process: automation button, Freeze, "+" on the chain of a group.

The kind of a node (collect/select/process) comes from its actions;
auto-branch creates the new node, not the switch.

## Decision (option A)

- The switch goes away; all controls are always visible
  (Record/Monitor/Insert, arm, automation, Freeze, "+" of the group chain).
- Favorite: star in the clip popover and on the section.
- Unchanged: node actions with their kind, auto-branch and its switch,
  all ops.
- Rejected: keep the switch; first only put it in the long list.

## Consequences

- The timeline shows more buttons at once — affects [I] (buttons
  visible).
- The chosen kind per node in the browser (`ACTION_KEY`) and
  `nodeModes()` are dropped.
- `docs/ui-checklist.md`, the `ui_html` markers and the drivers in
  `tools/ui_replay/` change along.
