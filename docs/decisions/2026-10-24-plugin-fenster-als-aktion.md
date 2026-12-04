# Changes in the plugin window are a node action

- **Status:** accepted — implemented in 3f291a3 (branch `folge-ui`)
- **Date:** 2026-10-24

## Context

`pluginWindow` opens the editor of a module (merge 13327a2). The window
itself does not change the edit (no undo, no action). What you turned in
the editor so far ended up silently in the plugin state of the current
node — without action, undo or auto-branch.

## Decision

When the window closes, dawd books a coalesced process action
`pluginWindow` on the node if the plugin state has changed — with undo
and auto-branch as for `setParameter`.

## Consequences

- Opening and closing without a change stay without an action.
- Auto-branch only kicks in on close (not while turning).
