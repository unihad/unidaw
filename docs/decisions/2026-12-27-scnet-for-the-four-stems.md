# SCNet XL IHF for the four stems

- **Status:** valid (with the approval of the PR)
- **Date:** 2026-12-27

## Context

`separateStems` made the four stems (drums, bass, other, vocals) with
HT-Demucs. The author of Demucs says that its weights are not covered by the
MIT license and are "provided only for scientific purposes"
(`github.com/facebookresearch/demucs/issues/327`, 2022-05-23).

SCNet XL IHF by ZFTurbo is MIT according to its author
(`github.com/ZFTurbo/Music-Source-Separation-Training/issues/245`, 2026-12-13).
It was trained on MUSDB18-HQ, a dataset "for educational purposes only"; the
author does not know whether that restricts the use of the model (issue #254).

Measured on six own mixes of 11 s with known tracks (free soundfonts, three
with a synthetic speaking voice, no real singing; mean SDR in dB, higher is
better):

| | drums | bass | other | vocals | all |
| --- | --- | --- | --- | --- | --- |
| HT-Demucs | 10.7 | 5.5 | 7.4 | 10.7 | 8.4 |
| BS-RoFormer ep17 (same author) | 12.4 | 6.2 | 7.9 | 14.2 | 9.8 |
| SCNet XL IHF | 15.1 | 9.5 | 10.0 | 14.1 | 12.0 |

## Decision

1. The four stems come from SCNet XL IHF. HT-Demucs with four stems is no
   longer downloaded or used.
2. As with [Mega 53](2026-12-27-mega53-weights-from-the-author.md), users
   download the author's own file (214 MB, checked by SHA-256), and unidaw ships
   only the graph (`dawd/launcher/scnet.onnx.gz`, 63 KB). It is part of the
   normal download.
3. Stems of a file are kept per model: `<config>/stems/<file> scnet/`. Stems
   made with HT-Demucs stay on the disk but are no longer read, so a
   reference is separated once more.

## Consequences

- It is slower. One pass over 11 s of audio (8.25 s of them new) took 33 to
  42 s on an 8-core laptop at a load of 14 to 19, so about four times the length of the
  song: around 13 minutes for three minutes, HT-Demucs a good 3. A whole song
  of 100 s took 12 minutes while other work kept the machine at a load of 31
  to 53. Not measured on a quiet machine. The job runs in the background, and
  the stems are kept.
- Progress moves once per pass, and cancelling takes effect after the running
  pass.
- About 5 GB of memory instead of 6.
- A song without vocals leaves a little more in the vocals stem than before
  (-45 and -42 dB below the mix in two mixes, HT-Demucs -55 and -53).
- Compared with the author's PyTorch model the graph differs by at most
  -110 dB in the stems that play (four of the mixes).
- If the author removes the file, the download fails until there is another
  source. A changed file fails the checksum. For another version of the
  model the graph is made again with `tools/build_scnet_graph.py`.
- An old `htdemucs.onnx` in the model folder can be deleted; the download
  script says so and does not touch it.
- HT-Demucs 6s is not part of this decision.
