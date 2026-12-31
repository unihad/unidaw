# MVSep Mega 53: the weights come from the author, unidaw ships only the graph

- **Status:** valid (with the approval of the PR)
- **Date:** 2026-12-27

## Context

The button ⧈6 and `compareClasses` need MVSep Mega 53. There was no ready ONNX
file: users had to export it with Python and torch (2.8 GB). The author gives
the weights out under MIT but does not own all the training audio and gives no
guarantee for it (`github.com/ZFTurbo/Music-Source-Separation-Training/issues/245`,
2026-09-25).

## Decision

1. `unidaw-fetch-models --mega53` (AppImage: `fetch-models --mega53`) downloads
   the author's own file from his GitHub release, checked by SHA-256. No
   Python. unidaw still ships no weights.
2. unidaw ships the graph of the model (`dawd/launcher/mega53.onnx.gz`,
   0.8 MB). It holds no weights; every one is read at its place in the author's
   file.
3. It stays out of the normal download: it more than doubles the size and needs
   about 10 GB of memory. The normal download names the option.

Not taken: a small file of our own with only the nine classes ⧈6 needs
(310 MB). It would make us the distributor of the weights, and
`compareClasses` needs all 53 classes.

## Consequences

- 1.4 GB instead of 2.8 GB on disk. The difference to the export is rounding.
- If the author removes the file, the download fails until there is another
  source. A changed file fails the checksum.
- An export made earlier keeps working and is not replaced.
- The graph fits exactly this file. For a new version of the model it is made
  again with `tools/build_mega53_graph.py`.
