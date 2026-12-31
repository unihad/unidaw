# Push 2 as a controller: pads, encoders and buttons through unidaw's own driver

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-05

## Context

Ableton Push 2 should control unidaw. The Tracktion Engine has no
control surface for Push 2 (only Mackie, Novation and others), so the
driver lives in unidaw. The maker publishes the MIDI protocol in the
"Push 2 MIDI and Display Interface Manual" (rev. 1.1, 2017,
github.com/Ableton/push-interface; licence: use of the manual granted,
no further rights). unidaw uses the MIDI numbers from it (facts of the
interface), no text, figures or code.

## Decision

- **Driver in unidaw** (`source/Push2.*`, op `push2`), on by default:
  unidaw opens every MIDI port whose name contains "Push 2" (looked for
  every 2 s, plug in/out at any time) and sets the device to its "Live
  port" MIDI mode. `push2 {port}` names another input instead. A test
  instance opens only the Midi Through loopback, and only when named.
- **Pads play the selected track** through a virtual MIDI input of the
  engine ("unidaw Push 2") — straight from the MIDI thread, with
  velocity, channel pressure and the touch strip as pitch bend. Layout:
  bottom left = C (note 36), a column right = a semitone, a row up = a
  fourth; Octave buttons shift by 12. Selected track: buttons under the
  display (8 per bank), arrows left/right, or `push2 {track}` / the
  "Pads play" field in the audio settings; default the first MIDI track.
- **Buttons and encoders become ops** through `executeOp` (guards, undo,
  auto-branch, guided steps and event log as from the UI): Play =
  play/stop (stops a recording), Record = record the pads into the
  selected track from the start of the section under the playhead (again
  = stop), Undo (Shift: redo). Encoders: Mix = 1 volume (0.25 dB per
  step), 2 pan; Device = 8 knobs of the module of the track (Page: next 8,
  arrows up/down: next module in the chain). Encoder values are bundled
  (60 ms), one gesture (pauses under 1 s) is one undo step.
- **An encoder plays on across an auto-branch**: the first value can open
  a new node, which loads another edit and stops playback; for a Push 2
  gesture unidaw starts playback again at the playhead.
- **LEDs show the state**: pads (C blue, others grey, held green, dark
  without a MIDI track), Play green while playing, Record red while
  recording, track buttons (selected white), Mix/Device. Never into the
  loopback — the LED messages would come back as pad presses.
- The device display is not part of this decision (see
  [2026-12-05-push-2-display-ueber-usbfs](2026-12-05-push-2-display-ueber-usbfs.md)).

## Consequences

- With Push 2 connected its pad input counts as an assigned input of the
  selected track: a record from the UI records the pads too. Without a
  connected Push 2 the leftover assignment in a song does not count.
- The physical Push 2 port is not offered as a normal MIDI input.
- `push2_flow` checks the mapping through simulated Push 2 messages on
  the loopback; the test project `push-2` and its guide lead through the
  check at the device.
