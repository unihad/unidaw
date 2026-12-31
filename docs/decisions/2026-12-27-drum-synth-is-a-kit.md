# The drum synth is a whole kit in one instrument

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-27

## Context

The modular synth engine gets a drum synth. One instrument could be one drum
(a kit is then nine modules joined by instrument layers) or a whole kit.
Drum clips, drum transcription and the Drum Kit all use the keys of General
MIDI on one track.

## Decision

- "Clatter" is **a kit**: nine drums on the General MIDI keys. Every drum
  clip plays it at once, without setting up layers.
- The engine learns kits, not only this instrument: a rack may carry `pads`
  (module, keys, choke group). A voice computes only the drum it plays.
- Every hit is a **one-shot** and starts from silence, so equal notes sound
  equal. A new hit cuts the last one of its group; a closed hat cuts the open
  one.
- Knobs a kit has no use for (voices, unison, glide) are not parameters.
- **One stereo output.** Every drum has Level and Pan; an effect on a single
  drum needs a second Clatter on its own track.

## Consequences

- 86 parameters. They are named after their drum ("Kick Tune"), and the
  device view groups them.
- The test phrase of the profiler is a melody, which a kit does not play:
  `tools/profile_plugin.py` measures the knobs of a drum on hits of that drum.
- Test: `clatter_flow`.
