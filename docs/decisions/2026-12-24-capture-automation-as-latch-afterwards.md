# Capture automation gives what recording would have given

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-24

## Context

Often a good fader or knob move happens while the record-automation button
is off. The user should be able to keep it afterwards, without playing it
again.

## Decision

- While the song plays and automation recording is off, unidaw remembers
  the moves of every control that can be automated (UI, OSC, controllers,
  API, open plugin window). Nothing is written until the user asks.
- One button "Capture automation" next to the record-automation button (op
  `captureAutomation`) turns them into curves. The result is what the
  record button gives: a control replaces its curve from its first move
  until stop, controls nobody touched stay, a loop overwrites itself.
- What counts is the last playback in which something was moved. Playing
  again just to listen keeps the moves.
- The capture is one undo step for all controls. It lands in the current
  node, without a new one.
- The moves live in memory only. Capturing uses them up; undo, redo,
  another node, another project or a restart forgets them, because they
  belong to the state in which they were made.
- A control moved while playing no longer stops playback when it opens a
  node of its own (first fader value: "Song: Mix"). Before, only
  controllers and automation recording played on.

## Consequences

- An agent that sets a value while the user listens is captured too: it is
  a move like any other.
- A control that already has a curve plays its curve while recording is
  off, so its move is not heard before the capture.
- Test: `capture_automation_flow`.
