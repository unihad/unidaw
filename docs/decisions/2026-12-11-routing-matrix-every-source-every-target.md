# Routing matrix: every source on every target

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-11

## Context

The routing matrix had tracks, modules and groups as sources and modules,
groups and Main as targets. A track could not be a target ("tracks have
no input"), and the inputs of the audio interface and the MIDI ports were
not in the matrix at all (only `assignInput` reached them).

What the engine allows (Tracktion Engine, checked in the source):

- Every node of the matrix is a track in the edit; an edge is an AuxSend
  at the end of the source and an AuxReturn on the target. An AuxReturn
  sums into whatever runs on its track, so it works on a normal track too:
  before the clips' signal reaches the fader and the sends of the track.
  This also renders, like every other edge.
- The engine also has "track as input device" (`AudioTrack::getWaveInputDevice`,
  `TrackWaveInputDeviceNode`), but it is left out of every render
  (`createLiveInputsNode` and the send after the track only run when not
  rendering) — the render would not match the mix.
- An input device is always aimed at a track: `InputDeviceInstance::setTarget`
  takes a track (or a clip slot), and the live input node is built per
  audio track (`createLiveInputsNode`). There is no way from an input
  straight into a bus.

## Decision

- **A track is a target.** `connect {from, to: track}` puts an AuxReturn
  (own bus number from the module sequence, `dawdInBus` on the track) at
  the start of the target track. The signal runs with the clips of the
  track through its fader and its chain. Type rules as everywhere: MIDI
  into MIDI tracks, audio into audio tracks; no loops. Level, automation of
  the edge and undo work as for every edge.
- A frozen track takes no input, and a track with an input does not freeze
  (the render of the freeze would miss the input and afterwards it would
  pass the switched-off chain unprocessed).
- **Inputs are rows of the matrix** (`in:<name>`, `routing.inputs`). They
  feed tracks only — the engine limit above. `connect/disconnect {from:
  "in:<name>", to: track}` is the same as `assignInput` / `clearInput
  {track, input}`: no node action, the recording takes every track with an
  input. Every other target gives "an input feeds tracks only - connect it
  to a track and route that track on".
- Unchanged on purpose: Main has no output (it is the sum), feedback and
  sidechain go into modules only, MIDI never reaches an audio target
  without an instrument. These are rules of the signal, not of the engine.

## Consequences

- `routingState` has the tracks as columns after Main; `inputs`,
  `inputMatrix` (cells like `matrix`) and, with `compact` + `reasons`,
  `inputReasons`.
- The Flow UI matrix (Routing, Complex) shows the track columns and the
  rows "In: …".
- Recording the output of a bus onto a track (resampling as a take) is not
  part of this; the edge into a track plays live and renders.
