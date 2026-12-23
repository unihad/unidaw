# Flow UI shows changes from outside at once

- **Status:** implemented (2026-10-31, manual check OSC)
- **Date:** 2026-10-31

## Context

The UI notices on the position poll (~120 ms) when the version of the
project has changed without it having sent anything itself — an agent,
an OSC controller or a script via the API. So far it then only showed
the button "Refresh"; only a click redrew. Manual check: fader and mute
sent via OSC arrived in the backend (`trackMix`), nothing moved in the
UI — with a controller in your hand you expect that live.

## Decision

- Every change from outside redraws the UI at once (agent and OSC
  alike); the refresh button goes away.
- Not in the middle of an interaction: as long as a mouse button is held
  (dragging), a field has focus, a popover is open or an own command is
  running, the redraw waits until the next poll after that.
- Rejected: only OSC live, agent still via the button; leave it as is.

## Consequences

- When an agent works, the UI moves with its steps.
- Own commands without a version check (sliders while dragging) trigger
  one redraw after release — the UI then shows the state of the backend.
- `docs/ui-checklist.md` (state) and the `ui_html` markers change along.

## Addendum 2026-12-18: the fields that talk to the agent

- **Status:** valid (with the approval of the PR)

After Enter the focus stays in the chat field of the Agent tab (and in
the search field of the palette after "Ask the agent"). With the rule
above the timeline then stood still while the agent created tracks and
clips, until a click somewhere else. These two fields (`#agentInput`,
`#paletteInput`) no longer hold the redraw back: the redraw never
rebuilds them, and the focus, the typed text and the caret stay where
they were. Every other field (rename, numbers, popovers) still holds it
back.
