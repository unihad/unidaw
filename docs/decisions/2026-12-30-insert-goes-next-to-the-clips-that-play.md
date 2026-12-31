# An insert goes next to the clips that play

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-30
- **Supersedes:** from
  [2026-10-29](2026-10-29-ueberlappung-fehler.md) the point "The Flow UI
  passes `newLane: true` on insert". The rest of it stays valid.

## Context

Every file inserted in the Flow UI got a lane of its own, as a take. Only
one lane of a track plays, so a second file at a free place of the same
track made the first one silent. Two files one after the other on one track
were not possible in the UI, only through the API.

## Decision

- **At a free place the file goes into the lane that plays.** Both files
  sound. This holds for the insert button, a drop on the timeline and a
  sample from the search.
- **Over a clip it is still a take:** a new lane, which plays and mutes the
  others. The status line names the clip in the way, the silent lane and how
  to hear it again.
- `addClip` knows this as `newLane: "overlap"`. Without it an overlap stays
  an error, and `newLane: true` still always makes a new lane.

## Consequences

- Several files dropped at once land at the same place, so from the second
  one on each is a take, as before.
- A take for comping that does not overlap the clips there goes into the
  same lane. Recordings still get a lane per take.
