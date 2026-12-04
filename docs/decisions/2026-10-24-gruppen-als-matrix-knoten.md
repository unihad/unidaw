# Groups are nodes of the routing matrix

- **Status:** accepted (branch `gruppen`, merge follows)
- **Date:** 2026-10-24

## Context

Group/submix tracks from the long list. The engine has folder and submix
tracks; but dawd routes signals through the routing matrix (AuxSends,
all track outputs into the void track).

## Decision

A group is a node `g<N>` of the routing matrix — a bus like Main
(hidden track with fader and sends). A member is every track whose path
to Main runs through the group; membership is read from the edges, no
second data store. No folder/submix tracks of the engine.

## Consequences

- Ops `createGroup`, `setGroup`, `removeGroup`, `groupMix`; own chain of
  the group; stems per group.
- Group mute/solo are listening aids as for tracks (decision 2026-10-20).
- Nested groups only via the matrix; recipes do not know groups yet.
