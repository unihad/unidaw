# MIDI-Learn: controller assignments belong to the song

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-05

## Context

A knob or fader of a MIDI controller (CC) should move a fader, a pan, the
wet of a module or a plugin parameter, and its moves should land as a
curve when automation recording is armed. Before, only the Flow UI, OSC
and the API could do that. Open question: does an assignment belong to
the song or to the computer (like the OSC and Push 2 settings in
`--config`)?

## Decision

- **Per song.** The targets are things of a song — `p3.Cutoff` or the
  volume of the track "Bass" mean nothing in another song. The
  assignments live in `<project>/midi-learn.json` and hold in every node
  of the song. They are a setting, not an edit: no node action, no undo
  step, a new node does not change them.
- **Track targets by name** (stable address, decision
  2026-10-24-spurnamen-als-adresse); modules, groups and clip plugins by
  their ids. A renamed or deleted track leaves the assignment `missing`.
- **Learn by click**: `midiLearn {learn}` / button "MIDI" in the
  automation lane; the next CC (port, channel, number) is the control.
  One control moves one target, a target has one control.
- **Values as the op of the UI control**: `trackMix`, `groupMix`, `setWet`,
  `setParameter` through `executeOp` — auto-branch, undo (one gesture =
  one step) and automation recording work as for the UI, OSC and Push 2.
  Volume follows the UI fader curve (-60..+6 dB, 0 = off).
- Absolute controllers (0..127) only; the Push 2 keeps its own control.

## Consequences

- The same controller layout has to be learned again in a new song.
  A global default layout would be a separate feature.
- unidaw listens on the MIDI inputs only while a song has assignments or
  while it learns.
- `midi_learn_flow` checks it through the Midi Through loopback.

Details: `ARCHITECTURE.md`, section MIDI-Learn.
