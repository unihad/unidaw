# Six stems with MVSep Mega 53

- **Status:** valid (with the approval of the PR)
- **Date:** 2026-12-26
- **Amended by:** [2026-12-27](2026-12-27-six-stems-only-with-mega53.md) (point 1: `stems: 6` alone is Mega 53 too, HT-Demucs 6s is gone)

## Context

Guitar and piano as stems of their own existed only in the API, with
HT-Demucs 6s. The author of Demucs says that its weights are not covered by
the MIT license and are "provided only for scientific purposes"
(`github.com/facebookresearch/demucs/issues/327`, 2022-05-23). MVSep Mega 53
is MIT according to its author, without a guarantee for the training data.

## Decision

1. The button ⧈6 on an audio clip splits it into drums, bass, vocals, guitar,
   keys and other with MVSep Mega 53. In the API:
   `separateStems {stems: 6, model: "mega53"}`. `stems: 6` alone stays with
   HT-Demucs 6s, which `describeLayers` uses too.
2. The 53 classes overlap, so they are combined:
   - drums: per time and frequency the loudest of `drums`, `kick`, `snare`,
     `hh` and `toms`
   - keys: the class `keys`, which holds piano, electric piano and organ
   - vocals and guitar: the classes `vocal` and `guitar`
   - other: the source minus the five, so the six add up to the source

Measured on six mixes of 10 s with known tracks (free soundfonts; SDR in dB,
higher is better; "no separation" is the mix itself):

| | drums | bass | guitar | piano, e-piano, organ |
| --- | --- | --- | --- | --- |
| no separation | -4.1 to -2.1 | -5.1 to -4.2 | -8.1 to -5.6 | -9.8 to -6.8 |
| HT-Demucs 6s | 3.3 to 18.7 | 2.8 to 10.5 | -3.1 to 5.8 | 0.0 to 1.6 |
| Mega 53, one class each | 1.6 to 14.1 | 8.7 to 13.2 | 0.0 to 9.6 | 0.9 to 10.3 |
| Mega 53, drums combined | 5.2 to 13.9 | | | |

- `drums` alone was almost empty in two mixes (1.6 and 2.1 dB), because the
  model put the kit into `kick`. Combined it is 5.2 and 5.5 dB there, and
  between 0.2 dB worse and 4.4 dB better in the others.
- `piano` instead of `keys` was 3.9 dB better in one mix and 10 dB worse in
  the one with an organ.

## Consequences

- Four of six sampled guitars were found (4 to 10 dB). The other two, one
  distorted and one clean, came out almost silent and landed in other stems. Synths
  are never a guitar.
- other is the weakest stem: every mistake of the five ends there.
- At most 60 s per call, about 10 GB of memory. Eight seconds took about
  85 s on a busy 16-thread machine.
- The model is not part of the normal download; without it the button gives an
  error that says so. How users get it:
  [2026-12-27](2026-12-27-mega53-weights-from-the-author.md).
