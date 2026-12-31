# Play starts where the clock stands

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-30

## Context

Stop left the playhead and the clock at 0:02.5, but the next Play started at
0:00, or at the start of the selected section. Going on from there needed a
click in the ruler.

## Decision

- **Play in the Flow UI starts where the clock stands**, and the clock never
  shows another place while stopped.
- **What was chosen counts, as for Record**
  ([decision](2026-12-30-recording-starts-at-the-playhead.md)): with a play
  cursor (click in the ruler) or a loop range (selected section or
  subsection) the clock goes back to its start at Stop, so you hear the same
  place again. With neither, Play goes on where Stop left it.
- **At the song end the clock goes to 0:00.** A Play at the end would stop at
  once.
- **The op `play` keeps its default**, the loop start or 0. Agents and scripts
  rely on it; `from` gives another place.

## Consequences

- To hear the song from the start again: Home, or a click at the start of the
  ruler. Guides that play twice say so.
- Push 2, Mackie Control and OSC follow the same rule since
  [Play on a controller starts at the clock](2026-12-30-controller-play-starts-at-the-clock.md).
