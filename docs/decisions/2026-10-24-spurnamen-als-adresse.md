# Track names are the stable address, indices only hold for the moment

- **Status:** accepted
- **Date:** 2026-10-24

## Context

Lanes (takes, inserts) are their own engine tracks and are appended to
`userTracks`; this makes the track indices jump after a recording (1k P9).
One index space applies to `state.trackList`, routing nodes `t<i>`,
node actions, automation ids and recipes. Stable indices would be a big
rework with an API break (facts: agent `kleinkram`, 2026-10-24).

## Decision

The indices stay as they are. Track names are the stable address (they
are accepted everywhere as `track`, `trackIndexFor` in
`OpRegistry.cpp`); an index only holds until the next change of the
track list.

## Consequences

- MCP docs and agent rules recommend track names and say that lanes take
  the indices at the end.
- Optionally `laneOf` in `state.trackList`.
