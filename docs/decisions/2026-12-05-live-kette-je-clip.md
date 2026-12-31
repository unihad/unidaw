# Live chain per clip: audio effects in the clip, not as modules

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-05

## Context

Every plugin in unidaw is a module: one plugin on its own bus track,
wired through the routing matrix. Effects on one clip only existed
rendered (`processClip`, 2026-10-26): the clip is computed offline through
modules and then plays a new file. What was missing is a chain that plays
live with one clip, can be automated and runs in the sandbox, so a clip
can sound different from the clip next to it on the same track.

A clip cannot be routed apart from its track. Sending from the clip into
module buses does not work in the engine: the clip node hides its inner
nodes from the graph and expects a chain without parallel inputs, so a
return cannot find a send inside a clip.

## Decision

- An audio clip can carry a **live chain** of audio effects in the
  engine's plugin list of the clip (`addClipPlugin`, `removeClipPlugin`).
  It is the one exception to "every plugin is a module".
- The chain runs right after the clip's audio, before its fades and
  before the chain of its track, live and in every render.
- A clip plugin has its own address `c<N>` (or a name from the same
  namespace as modules and groups). Parameters and automation take it like
  a module id; automation is in song time and moves with the clip.
- VST3/LV2 at a clip run in the plugin sandbox like modules.
- Not included: wet knob, sends, plugin window, recipes, LFO. A reverb
  tail ends at the clip end — for tails a module in the track chain or
  `processClip` with `tail` stays the way.
- `processClip` refuses a clip with a live chain (it would act twice).

## Consequences

- `state` shows the chain per clip (`plugins`), the Flow UI edits it in
  the clip popover.
- Section ops leave clip-plugin automation alone; a sync pass after every
  change moves the curves with their clip and gives copies new ids
  (`ARCHITECTURE.md`, section "Live chain per clip").
- Plugin windows, recipes and LFOs for clip plugins can come later
  without changing this model.
