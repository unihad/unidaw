# Automation recording in the Flow UI: one record button

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-05
- **Changed in part by:** [2026-12-30](2026-12-30-automation-recording-modes-in-a-menu.md)
  (touch and write are in the Flow UI too, in a menu next to the button)

## Context

The record-automation button in the transport bar cycled through four
modes (off → latch → touch → write). In a manual check the modes were
not understandable: a user wants one record button that is on or off,
as in other DAWs.

## Decision

- The button is one **on/off switch**. On arms the mode latch.
- While it is on and the song plays, every control the user moves
  (fader, pan, wet, plugin knob — in the UI, over OSC or the API)
  replaces its curve from the first move until stop. Curves of controls
  nobody touches stay as they are.
- The modes touch and write stay in the API (`automationRecord {mode}`)
  for agents. If an agent armed one of them, the button shows its name
  and a click turns recording off.

## Consequences

- The guided test "Record a fader move" and the test project say "switch
  on the record-automation button" instead of naming a mode.
- `automation_record_flow` checks that the button only switches between
  off and latch and that an untouched curve stays during a pass.
