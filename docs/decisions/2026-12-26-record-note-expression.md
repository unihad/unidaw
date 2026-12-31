# Recording keeps the expression per note, MPE is recognised from the notes

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-26

## Context

Clips carry bend, pressure and slide per note, and unidaw plays them to other
devices. A recording lost them. The engine records MPE only from devices with
"Seaboard" in their name and puts the channels of all others on one. It reads
every input as MIDI 1.0, where the per-note messages of MIDI 2.0 do not exist.

## Decision

- **No switch.** A take is MPE when its notes lie on two or more of the
  channels 2–16 and none on channel 1. If the keyboard has announced an MPE
  zone, one note on channels 2–16 is enough.
- **MIDI 2.0 gets a second connection** next to the one of the engine, only for
  devices that offer the protocol. It reads the per-note messages. The notes
  themselves still come through the engine.
- Both kinds take **the same way into the clip** as an MPE .mid file.
- Keyboards without expression per note record as before: wheel, pressure and
  controllers stay curves of the clip.

## Consequences

- A keyboard split over the channels 2 and 3, with nothing on channel 1, is
  taken for MPE: its wheel then bends each note, at the MPE range.
- An MPE keyboard that announces no zone and plays its whole take on one
  channel is not recognised.
- While playing live, a 4OSC with the setting MPE hears the per-note messages of
  a MIDI 2.0 keyboard too (since 2026-12-27). Other instruments do not tell
  whether they read MPE; they hear the notes without them. They are in the take.
- Tests: `record_expression_flow`, with two keyboards of its own, and
  `live_expression_flow`.
