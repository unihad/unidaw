# External devices are an instrument module; note expression goes as MIDI 2.0 or MPE

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-26

## Context

Note expression over MIDI 2.0 and names for controllers only make sense for a
device outside unidaw, and no MIDI track could play one. Tracks reach their
sound only through modules of the routing matrix.

## Decision

- An external device is a **built-in instrument module**, "External MIDI". It
  sends the notes of its track to a MIDI port and is silent itself. No MIDI
  output next to the matrix.
- **Protocol per port**: a port that offers MIDI 2.0 gets it, all others get
  MIDI 1.0. The user can force one of them.
- Expression per note goes as **per-note messages on one channel** in
  MIDI 2.0 and **as MPE** in MIDI 1.0. The clip and its ops stay as they are.
- **Controller names belong to the module**, not to the clip or to the
  computer: they come along with the song, presets and recipes. A name works
  as an address in `setControllers`, so it is unique per module.
- The sound of the device is **not recorded by itself**. Renders say that it
  is missing, freeze refuses.

## Consequences

- A song keeps its port by name. On another computer the port is chosen
  again; the names stay.
- There is no library of device definitions. A preset of the module does that.
- Reading MIDI 2.0 from a keyboard is a feature of its own.
- Test: `external_midi_flow`, with a MIDI 2.0 device of its own.
