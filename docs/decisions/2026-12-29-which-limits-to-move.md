# Which limits of unidaw get moved

- **Status:** valid (2026-12-29)
- **Date:** 2026-12-29

## Context

[limits.md](../limits.md) measures where unidaw gives in,
[limits-strategies.md](../limits-strategies.md) rates seven steps against it
by benefit, effort and risk. The numbers below are those of that document.

## Decision

Steps 1 to 5 are built for v0.5:

1. Remember the routing until something in the song changes it.
2. Send the UI only what it shows: the short form of `state`, the routing
   matrix only for the Routing tab.
3. Stop reading the project file for its path after every change.
4. Ask for the content of a clip once, draw only the visible clips.
5. Long analyses run in the background as jobs.

Not in v0.5: step 6 (all stems in one render) and step 7 (mode for recording
with low latency). Both are large, and 7 needs a quicker freeze first.

## Consequences

- Steps 2 and 3 come after step 1, because they only pay off with it. Steps 4
  and 5 do not depend on the others.
- Each step measures the same sizes as `limits.md` again at its end and
  updates the numbers there.
- The trial version of step 1 crashed in two tests. It is not taken over; the
  real version has to be green in all tests of routing, groups, sidechains,
  undo and automation.
- With step 5 the answer for a long file comes later, as a job. Agents and the
  UI have to wait for it; short files can keep the direct answer.
- Exporting stems still takes one render per stem, and small buffers keep
  their limits.
