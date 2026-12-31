# Sections as time ranges, material across section boundaries

- **Status:** accepted — implemented with the merges f62007a and 2798421
- **Date:** 2026-10-24
- **Supersedes:** from `decision.2026-10-12-*` (older decision, `README.md`) the rule "recordings are
  punch-bounded and stop at the section end".

## Context

So far a section limited its material: inserting cut at the section end,
recording stopped there, section ops only took along clips that started
in the section. Recordings and clips longer than a section did not work
that way.

## Decision

- Sections stay time ranges without gaps; material (audio, MIDI,
  recordings) and automation may run across section boundaries.
- Recording starts at the start of the section and runs until stop.
  (Superseded for the Flow UI:
  [2026-12-30](2026-12-30-recording-starts-at-the-playhead.md), from the playhead.)
- If material reaches past the last section, a new section is created
  automatically (auto-section) up to the end of the material.
- Section ops act on the time range: delete and shorten cut material at
  the boundary; inserting time (lengthen a section, insert before) splits
  a clip at the insert point; move and copy take along the clip parts and
  the automation of the range.
- treeCompact: a favorite section protects all clips that touch it; if a
  clip protected this way reaches into a non-favorite section, that
  section stays (it then does not protect its other clips).
- The auto-section is a node action `addSection {auto: true}` in the same
  node as the op that triggered it.

## Consequences

- Details and implementation: `ARCHITECTURE.md` ("Sections as time
  ranges").
- Recipes: "cut automation at the end of the target section" is dropped.
