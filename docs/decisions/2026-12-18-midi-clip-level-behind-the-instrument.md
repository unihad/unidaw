# The level of a MIDI clip is a gain behind the instrument

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-18

## Context

`setClip gainDb` on a MIDI clip used the engine's clip volume, which only
scales the note velocities. How much quieter the clip got depended on the
instrument: 4OSC at Amp Velocity 100 % made −13 dB into about −30 dB, at
30 % into about −7 dB; a pad preset in a field test changed by 0.3 LU for
−13 dB; the sampler never went below −20 dB. A MIDI clip could only get
quieter (−100..0), and the reply carried a hint to automate the track
volume instead. An audio clip has a plain gain in dB (−48..24).

## Decision

- `gainDb` of a MIDI clip is a level in dB, −48..24 like an audio clip.
  The velocities stay as they are.
- It sits right behind the instrument of the track, before its effects —
  where the gain of an audio clip sits too (before the chain of the track).
- The level of a clip holds from its start until the next clip of the
  track starts (not only to its end), so release and reverb of its last
  notes keep its level. A short ramp (5 ms) before each clip start avoids
  clicks.
- An instrument that also plays other tracks gets no clip level: the
  level would change those tracks too. `setClip` refuses a level ≠ 0 there
  with the instrument and the tracks in the error.
- Older projects keep their velocity scaling until the clip gets a new
  `gainDb`.

## Consequences

- One hidden plugin per instrument (`ClipLevelPlugin`, `source/ClipLevel.*`)
  carries the steps of its track; it is placed, updated and removed after
  every change of the edit and after loading one. It is not a module and
  does not show up in the routing.
- Freeze renders the level in; renders, stems and the live playback have
  it like any plugin on the track.
- Clip level and track volume automation are separate: the fader stays
  the place for the whole track.
