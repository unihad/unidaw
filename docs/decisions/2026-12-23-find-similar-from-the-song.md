# Find similar sounds, starting from the song

- **Status:** accepted (2026-12-23: build it; the scope below with the
  approval of the PR)
- **Date:** 2026-12-23

## Context

Similarity search was on the list of features not to build. By now other
DAWs have a "find similar", and unidaw has most of the parts:

- `findSamples {like}` ranks the analyzed samples by sound. The reference
  is a file, a range of a file, or a range of the mix (section, time range,
  track).
- `findPresets {like}` does the same for the cataloged presets.
- `matchSound` renders presets of an instrument against a reference part.

In the Flow UI only a small part of this is reachable: ≈ sits on the
samples and hits of the sampler card and starts from a whole file. Nothing
starts from what is in the song, and presets can be searched by a text
description only, not by a reference. A feature that is reachable only
through the API counts as unfinished.

## Decision

unidaw gets "Find similar" in the Flow UI, on top of the ops that exist:

1. **Samples:** start from an audio clip, a marked range of it, or a track;
   the hits can be heard and put into the song.
2. **Presets:** start from the same places; the hits are cataloged presets,
   which can be heard and loaded.

Two separate steps, samples first. No new model and no second index: the
search stays with the CLAP vectors and measured features unidaw has.

## Consequences

- The locks per folder stay as they are: a file from a folder without sound
  analysis is neither a hit nor a reference, also as a copy in the project.
- Samples without sound analysis and presets without a vector are not
  found; the UI says so instead of showing an empty list.
- `matchSound` stays the slower, more exact way for an instrument against a
  reference part.
- Search by words stays in the global search.
