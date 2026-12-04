# Sends after the chain are post-fader sends

- **Status:** accepted — implemented in 8ae438c (branch `folge-routing`)
- **Date:** 2026-10-24

## Context

The fader of a track sits at the end of its own chain (`faderTrackOf`,
decision from findings 1m). A send after the last module so far made the
chain "complex"; then the fader slipped in front of the chain, and every
send from the mixer was pre-fader (report of the mixer agent).

## Decision

A send after the last module of a track does not count as a branch.
The fader stays at the end of the chain, the send leaves after the fader
(post-fader send).

## Consequences

- Adapt `deriveChain`/`faderTrackOf` and the simple view; the mixer
  shows such sends as POST.
- Existing projects: the fader moves to the end of the chain on load
  (`syncFaders`), levels stay.
