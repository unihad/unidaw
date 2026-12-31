# Recording starts at the playhead

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-30
- **Supersedes:** from [2026-10-24](2026-10-24-sections-als-zeitbereiche.md)
  the rule "recording starts at the start of the section" — for the Flow UI

## Context

A click in the ruler at 5 s and then R recorded from 0, the start of the
section. The status line named only the section. To record from bar 9 you had
to split the section.

## Decision

- **R in the Flow UI records from where the playhead stands.** What was chosen
  last counts: a click in the ruler sets the play cursor; selecting a section
  takes the cursor away, then the take starts at the section start. With
  neither it starts at the playhead, and the playhead comes back there after
  the stop, so the next take starts at the same place.
- **The status line names the start** as time, bar and section.
- **With the loop on the take starts at the loop start.** The engine records
  loops only this way; the status line says so.
- **The op `record` keeps its default**, the section start. `start` (seconds)
  or `startBeat` count from there, like in `addMidiClip`. The reply carries
  the song time.

## Consequences

- Push 2 and Mackie Control still record from the start of the section under
  the playhead.
- Click, count-in and punch-in are not part of this.
