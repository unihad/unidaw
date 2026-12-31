# Melodic stretching runs Rubber Band R3 with the short window

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-30

## Context

Audio clips that were transposed, stretched, warped or followed the tempo
were out of tune with the rest of the song: a sine of 440 Hz was +19.7 cents
off at +12 semitones and +19.8 cents at half speed. The engine ran the mode
melodic on Rubber Band R2 in real time. Measured with Rubber Band alone, R2
is up to 60 cents off with every window size; R3 is exact.

## Decision

- The mode melodic (default) runs R3 (`OptionEngineFiner`) with the short
  window, patch `dawd/patches/tracktion-rubberband-r3-melodic.patch`.
- Not the standard window of R3: it needs about three times the CPU, and
  every stretched clip computes while the song plays.
- The mode percussive stays on R2: it keeps the attack of drums best. It is
  not in tune — tones belong in melodic.

## Consequences

- Tones land within 3 cents (test `stretch_tuning_flow`).
- Stretched clips of existing songs sound different: in tune.
- CPU per clip stays about the same.
