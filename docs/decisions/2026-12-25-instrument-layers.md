# Instrument layers are modules of the matrix with one sum

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-25

## Context

One MIDI track should play several instruments as one: a thicker sound, a
split by key, another sound for hard notes. The matrix could already feed two
instruments from one track, but then the track had no common chain, its fader
sat at only one of them, freeze refused it, and nothing chose which notes an
instrument plays.

## Decision

- A **layer is a normal instrument module**. Not a container plugin with
  instruments inside: presets, plugin windows, parameters, automation and the
  sandbox work per module and would all need a second address.
- All layers run into **one sum module**. Chain, fader, clip level, sends and
  freeze of the track go on behind it, as with one instrument.
- The **filter per layer** has the range of keys, the range of velocities,
  transpose and on/off, plus level and pan into the sum. Ranges count the
  notes as played. Controllers, pitch bend and pressure reach every layer.
- The stack is **read from the graph**, not stored next to it. Whoever wires
  it differently in Complex gets a complex routing, nothing breaks.
- A track with several layers has no "the" instrument: `pickInstrument` needs
  the layer to replace.

## Consequences

- The layers cost CPU like separate instruments; freeze takes it away.
- No crossfade between ranges and no filter by MIDI channel yet.
- An op that asks for the instrument of a track must ask for all of them
  (`instrumentsOf`).
- Test: `instrument_layers_flow`.
