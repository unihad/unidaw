# Every offline render starts from silence; held notes extend the pre-roll

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-11
- **Extends:** [2026-10-30-analyse-vorlauf](2026-10-30-analyse-vorlauf.md)

## Context

The fixed pre-roll of 2 s (2026-10-30) left two gaps:

- A window that starts before 2 s has a shorter pre-roll and inherited the
  rest of the previous render: Surge XT "Cyber Pad", window 0.50–0.56 s,
  first measurement −33.6 dB, second −27.1 dB. Measured again: fresh
  −37.1 dB, after a render that ended in a held chord also the full render
  from 0 s −29.0 / −27.8 dB. The engine resets a plugin only when sample
  rate or block size change; the `reset()` of an external plugin does not
  stop its voices (Surge XT unchanged with `reset()` alone).
- An envelope longer than 2 s restarted at the start of the pre-roll: 4OSC
  with a 6 s attack, chord from 0 s, window 7.00–7.06 s −11.3 dB against
  −6.9 dB in the full render.

## Decision

- Every offline render (render, analysis, freeze, bounce, clip render …)
  first brings all plugins of the edit to silence: `reset()`, and external
  plugins (VST3, LV2, also in the sandbox) get all notes off, sustain off
  and silent blocks until their output stays below −100 dB for 100 ms, at
  most 10 s.
- A MIDI note that already sounds at the window start extends the pre-roll
  back to its start, at most 30 s before the window. Without such a note
  the pre-roll stays 2 s (from 0 s at the latest).

## Consequences

- A render sounds the same no matter what was rendered before (within the
  plugin's own randomness — Surge XT about ±1 dB).
- A render costs the silent blocks of each external plugin with a tail
  (a plugin that never gets quiet: 10 s of offline processing).
- A window inside a long held note renders up to 30 s more.
- The feedback ring of the routing (`Feedback.*`) is not cleared.
- Test `analyse_vorlauf_reset_flow`.
