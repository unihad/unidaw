# Analyses of more than 60 s of audio are jobs

- **Status:** valid (with the approval of the PR)
- **Date:** 2026-12-29

## Context

All ops run on one thread. An analysis held it to the end: 1 to 11 s for a
song of 4 minutes, up to 10 minutes for an hour of audio
(`docs/limits.md`). Meanwhile no fader moved and no other command answered.
Only stem separation ran beside the rest.

## Decision

- **Over 60 s of audio** `analyze`, `detectTempo`, `detectKey`,
  `analyzeStructure`, `analyzeHarmony`, `describeDrums`, `extractGroove`,
  `findRepeats`, `findClicks`, `audioToMidi` and `analyzePitch` answer at once
  with a job. `jobStatus` gives the progress and then the same fields as the
  direct answer; `cancel` ends it. Up to 60 s the answer is direct as before.
- **`background: true | false`** in the command overrides the limit.
- **The limit is a length, not a time.** The same call always answers the same
  way, whatever the machine does. 60 s is also the limit of
  `compareReference` for the articulation.
- **An analysis of the song describes the song at the time of the command.**
  A copy is rendered in small steps; edits meanwhile do not count.
- **One analysis at a time**, next to a running separation.

## Consequences

- A client that expects the result in the answer of a long analysis has to wait
  for the job, or send `background: false`.
- The copy loads the plugins of the song once more. With many external plugins
  that is a noticeable wait at the start.
- `addMidiFromAudio` changes the song and stays direct, and so do the
  comparisons with a reference.
