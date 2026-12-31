# Drum stems with the Inverse Drum Machine

- **Status:** valid (with the approval of the PR)
- **Date:** 2026-12-25

## Context

`separateStems` gives the drums as one stem. Other DAWs split them further
into kick, snare, hi-hat, toms and cymbals. The license of the weights
decides which model is possible (checked 2026-12-25):

| Model | Weights | Usable |
| --- | --- | --- |
| LarsNet | CC BY-NC 4.0 (README of the authors) | no |
| DrumSep MDX23C (5 and 6 parts) | no license stated; a re-uploader says CC BY-NC-SA | no |
| DrumSep (Hybrid Demucs) | code MIT, weights not in the repo and no license stated; no hi-hat of its own | no |
| MVSep Mega 53 | MIT according to the author; kick, snare, hi-hat, toms, but no cymbals class; ~10 GB RAM | no (cymbals missing) |
| Inverse Drum Machine | Apache-2.0 repository that contains the checkpoint; training data StemGMD is CC BY 4.0 | **yes** |

The authors of the Inverse Drum Machine do not mention the weights
separately. That is the same case as basic-pitch, which unidaw already uses.

## Decision

1. `separateStems {stems: "drumKit"}` uses the Inverse Drum Machine: two ONNX
   files, 2.5 MB together, downloaded by `unidaw-fetch-models` like the other
   models (fixed revision, SHA-256). The export comes from a third party; its
   output was compared with the authors' checkpoint and is the same.
2. The synthesized sound of the model is only used as a mask. The parts are
   always the source, split up, and add up to it. What belongs to no hit goes
   to the cymbals.
3. unidaw prepares the input and corrects the hits: full scale level, unsure
   hits at onsets of the audio, hits of the own drum detector
   (`describeDrums`) as well, gains fitted to the audio.

Point 3 was measured on 21 patterns (6 sampled kits, 1 synthesized kit,
known single drums; median SDR in dB, higher is better). "With point 3" is
the built version, the other rows come from the prototype:

| | kick | snare | hi-hat | toms | cymbals |
| --- | --- | --- | --- | --- | --- |
| no separation | -0.5 | -7.6 | -16.4 | -1.7 | -10.8 |
| model as published | 5.6 | 6.2 | -4.7 | 4.5 | 0.9 |
| with point 3 | 8.5 | 7.0 | -0.6 | 6.8 | 2.9 |
| all hits known (limit) | 13.3 | 8.3 | 0.7 | 10.0 | 4.5 |

Adapting the sounds of the model to the audio (NMF with free spectra) gave
nothing and was left out. Without the own detector the model missed the
snare of the built-in Drum Kit completely.

## Consequences

- Kick, snare and toms are good to work with. Hi-hat and cymbals share sound
  with each other and with the snare.
- The source must be drums. In a full mix the other instruments land in the
  cymbals; the way there is the drums stem first.
- Electronic drums far from an acoustic kit separate less well. With the
  built-in Drum Kit kick and snare work, its synthesized cymbals land mostly in
  the hi-hat; the test project therefore has no cymbals.
- At most 10 minutes per call: four minutes of audio took 45 s and 1.4 GB on
  a busy 16-thread machine.
- A better model with a free license can replace this one behind the same op.
