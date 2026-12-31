# Moving the limits of unidaw

[limits.md](limits.md) says where unidaw gives in. This document says what can
be done about it: per limit the ways, what each one brings, what it costs and
what can go wrong. Steps 1 to 5 were chosen for v0.5
([decision](decisions/2026-12-29-which-limits-to-move.md)).

**The short version**

- Most limits of big songs have the same cause: unidaw works out the routing of the song
  again for every single track, many times per second. Remembering the result
  takes `levels` from 1.7 s to 6 ms at 45 tracks, and a fader from 2.1 s to
  0.13 s.
- This is step 1. Steps 2 and 3 only pay off after it, and then take `state`
  at 45 tracks below 0.1 s too.
- Steps 1 to 5 make unidaw itself quicker, without a new mode or a new button.
  A mode for recording with low latency is step 7.

## How it was measured

Small experiments in a throwaway build, each against the unchanged build, on
the machine of `limits.md`, on 2026-12-28. Song: the one of `limits.md`
("Whole songs"), playing, buffer 512.

- **Compare the two columns with each other, not with `limits.md`.** Other work
  ran on the machine meanwhile, so the "now" values are higher than there.
- "Same result" is only said where the output was compared.
- Effort: small = a few lines in one place, medium = several files with their
  own tests, large = changes how a whole part works. This is a judgement, not a
  measurement.

## Recommended order

| | Step | Moves which limit | Benefit (measured) | Effort | Risk |
|---|---|---|---|---|---|
| 1 | Remember the routing | songs with many tracks: fader, levels, undo, open, UI | 45 tracks: fader 2.1 → 0.13 s, `levels` 1.7 s → 6 ms | medium | medium |
| 2 | Send the UI only what it shows | reply of `state` | 45 tracks: 1.0 s → 43 ms after step 1 | medium | low |
| 3 | Stop reading the project file for its path | fader, add track, add effect | 30 tracks: fader 124 → 28 ms after step 1 | small | low |
| 4 | Ask for clip content once, draw only what is visible | UI with many clips | 1,280 clips: 1,280 → 160 requests per fader move; zoom step 0.4 → 0.06 s | medium | medium |
| 5 | Analyses in the background | unidaw stands still during an analysis | 12 min of audio: others wait 0.6 instead of 7.2 s | medium | medium |
| 6 | Render all stems in one pass | export of stems | small part 13 %; the whole not measured | large | medium |
| 7 | Mode for recording with low latency | small buffers | 45 tracks at buffer 64: load 87–91 → 59–62 %, no dropouts; but freezing took 3 min | large | medium |

Steps 1 to 3 belong together and come first. 4 and 5 are independent of them
and of each other. 6 and 7 can wait; 7 needs the quicker freeze from 6.

## Songs with many tracks

Limit before step 1: at 45 tracks with 110 modules a fader took about 1 s,
`state` 5 s.

**Where the time goes.** To answer which fader belongs to a track, unidaw goes
through all cables of the song. It does that for every track, for every
`levels` (the UI asks ten times per second), every `state` and after every
change. At 30 tracks that is 99 % of the time of `levels`, 78 % of a fader,
80 % of `state` and 65 % of an undo (profiles).

### 1. Remember the routing

Keep the list of modules, cables and faders until something in the song
changes them.

**Built (2026-12-29)**; how it works: `ARCHITECTURE.md`, routing matrix. Old and
new build in the same run at 45 tracks: `levels` 1,170 → 2 ms, fader 1,401 →
174 ms, `state` 7.3 → 0.8 s, undo 2.5 → 0.5 s, open 2.4 → 0.26 s. `limits.md`
has the values after it. The text below is from the experiment before.

| ms | 15 tracks, now | with it | 30, now | with it | 45, now | with it |
|---|---|---|---|---|---|---|
| `levels` | 42 | 1.3 | 288 | 1.7 | 1,705 | 6.2 |
| fader | 97 | 44 | 398 | 124 | 2,099 | 133 |
| `state` | 373 | 106 | 1,950 | 479 | 9,525 | 1,014 |
| undo | 358 | 135 | 859 | 455 | 2,500 | 576 |
| add a track | – | – | 311 | 126 | 1,291 | 124 |
| add an effect | – | – | 350 | 107 | 1,281 | 117 |
| open the song | 151 | 94 | 707 | 215 | 2,676 | 247 |

- With it, 60 tracks react about like 45: `levels` 5 ms, fader 0.36 s, undo
  0.57 s, open 0.27 s.
- **Risk:** if one change is missed, unidaw works with old routing: a fader
  then moves the wrong level, or unidaw crashes. The throwaway version shows
  it: nine tests of routing, undo, recipes and automation passed, but two
  crashed (`routing_tree_flow` while removing an effect, `delete_track_flow`).
  The real version has to solve that first; the tests find it. Groups,
  sidechains and the rest of the suite did not run on it.
- It also takes most of the load off the main thread that the level polls of
  the UI cause. Whether that alone ends the dropouts with 64 groups was not
  measured.

### 2. Send the UI only what it shows

`state` carries the whole routing matrix with a text per cell, although only
the Routing tab shows it. A short form without it exists (`compact`); the UI
does not use it. unidaw also writes every full reply into its log.

| after step 1 | 30 tracks | 45 tracks | 60 tracks |
|---|---|---|---|
| `state` | 479 ms, 2.4 MB | 1,014 ms, 5.2 MB | 1,450 ms, 9.1 MB |
| short form | 26 ms, 0.06 MB | 43 ms, 0.08 MB | 43 ms, 0.11 MB |

**Built (2026-12-29)**; how it works: `ARCHITECTURE.md`, routing matrix. The UI
asks for the cells only for the Routing tab in Complex, and for the row and
column of one track in the track window; the log no longer keeps the reply of
`state`. Measured with `limits.md`: 30 tracks 21 ms and 0.06 MB instead of
192 ms and 2.45 MB, 45 tracks 39 instead of 385 ms, 60 tracks 54 ms and 0.14 MB
instead of 718 ms and 9.2 MB. The table and the points below are from the
experiment before.

- **Risk:** low. Four places in the UI read the matrix.
- Without step 1 it brings little: the short form still takes 6.1 s at 45
  tracks.

### 3. Stop reading the project file for its path

After every change unidaw checks whether it can take an undo step. For that it
only needs the path of the project file, but reads the whole song to get it.
With this and smaller corrections, 30 tracks after step 1: fader 124 → 28 ms,
add a track 126 → 28 ms, add an effect 107 → 23 ms.

**Built (2026-12-29).** The path now comes from the edit itself. Old and new
build in turn at 30 tracks (machine busy, so only compare the two): fader
156 → 83 ms, add a track 116 → 23 ms, add an effect 111 → 21 ms. `limits.md`
has the values on a quiet machine: a fader takes 13 instead of 48 ms at 30
tracks, 25 instead of 111 ms at 60. The numbers above are from the experiment
before.

- **Risk:** low; one line, covered by the undo tests.

### Not worth it now

- **Undo without loading the song again.** 59 % of the remaining undo time is
  loading. After step 1 an undo takes 0.6 s at 45 tracks, which is below the
  mark of 1 s. The change would be large and touches every op.
- **Several threads for the ops.** The engine expects changes on one thread.
  Large, high risk, and steps 1 to 3 remove the reason.

## Flow UI with many clips

Limit: from 1,280 clips zooming falls to 10 frames per second.

### 4. Ask for clip content once, draw only what is visible

| 1,280 clips | now | with it |
|---|---|---|
| requests for clip content per fader move | 1,280 | 160 with only the visible clips |
| redraw, zoomed in (160 clips visible) | 336 ms | 128 ms |
| zoom step, whole song visible | 342–409 ms | 33–60 ms |

- **Requests:** the UI throws away the content of all clips after every change
  of the song, even a fader move. If it keeps the content until that clip
  changes, a fader move should need none; this part was not built.
- **Zoom step:** scale the picture that is there and draw it sharp after the
  last step.
- **Only visible clips:** helps when zoomed in. With the whole song in view it
  brings little.
- **Risk:** medium. Drags, keyboard focus and guided steps rely on clips that
  are in the page.
- Building only the buttons of a clip later brought no clear benefit.

## Analyses

Limit: an analysis stops everything else, 1 to 11 s for a 4 min song, up to
10 min for an hour.

### 5. Analyses in the background

**Done on 2026-12-29** ([decision](decisions/2026-12-29-long-analyses-are-jobs.md)):
with 12 min of audio other commands wait at most 6 ms, with the own song
0.3 s; `audioToMidi` takes 14.6 s for 12 min and 69 s for 60 min.
What follows is the state before.

Stem separation already runs beside the rest. The same way for `detectTempo`
with 12 min of audio: the longest wait of another command falls from 7.2 to
0.6 s, the tempo found is the same, the duration too.

- To do for `analyze`, `detectTempo`, `detectKey`, `analyzeStructure`,
  `analyzeHarmony`, `describeDrums`, `extractGroove`, `findClicks`,
  `findRepeats`, `audioToMidi` and `analyzePitch`. Short files can keep the
  direct answer.
- The remaining 0.6 s is loading the audio. An analysis of the own song has to
  render first, and that part was not tried.
- **`audioToMidi` itself** searches all notes again for every note. Without
  that: 12 min in 21.9 instead of 47.7 s, with the same notes. 60 min took
  106 s (532 s in `limits.md`).
- **Risk:** medium. For long files the answer comes later as a job, so agents
  and the UI have to wait for it.

## Export of stems

Limit: 16 tracks take twice as long as the song plays.

### 6. Render all stems in one pass

unidaw renders the whole song once per stem.

- **Small part, measured:** the engine builds its list of nodes again for every
  block. Once per render is enough: 8 stems in 19.4 instead of 22.3 s (13 %).
  Needs a patch of the engine.
- **The whole:** write all stems during one render. The mix of the same 8
  tracks takes about 4 s, so that is the lower bound. Not built.
- **Middle way:** render only the tracks a stem needs. A song with one track
  took 1.4–2.0 s, a stem 2.4–2.8 s.
- **Risk:** medium. Shared reverbs, sidechains and groups must sound in each
  stem as they do now.

## Small buffers and recording

Limit: with buffer 64, 30 tracks play clean and 45 have the first dropouts.

### 7. Mode for recording with low latency

A switch that freezes everything except the tracks you record, sets a small
buffer, and takes both back afterwards. Freeze exists already.

| Buffer 64, with steps 1 and 3 | audio load, % (two runs) | dropouts | freezing took |
|---|---|---|---|
| 45 tracks, live | 87 / 91 | 6 / 0 | – |
| 45 tracks, 5 of them live | 62 / 59 | 0 / 0 | 177 s for 40 tracks |
| 60 tracks, live | 104 / 106 | 98 / 550 | – |
| 60 tracks, 5 of them live | 73 / 77 | 0 / 5 | 310 s for 55 tracks |

- **What stands in the way:** freeze renders one track after the other, 4 to
  6 s each. Nobody waits three minutes before a take. The mode needs step 6
  first (all stems in one pass) or a freeze in the background.

- **Warped and stretched tracks:** 64 of them load the audio side with 73 %, 64
  plain ones with 7 % (`limits.md`). Freeze renders the stretching too, so it
  helps here as well.
- **Risk:** medium. Frozen tracks are locked, and the mode has to bring back
  exactly the state from before.

A mode for mixing big songs is not recommended: steps 1 to 3 give the same
without a switch.

## Smaller limits

| Limit | Way | Recommendation |
|---|---|---|
| 16,000 notes in a clip took 1.2 s to write | put notes in order before adding: 0.6 s, same notes; the rest sits in the engine | done with step 3 (2026-12-29); the engine only if somebody needs it |
| Six stems: 60 s of audio, 7.8 GB | cut the song into pieces of 60 s | later: about 10 min per minute of song stays, the seams are untested |
| 50 undo steps, 400 tracks and modules | raise the number | not needed: the main thread gives in long before |
| Recording on 13 tracks, 1,500 clips and 13 sends per track, silence on overload, Guise at small buffers | are bugs, not strategies | fixed separately |

## What was not measured

- The benefit of steps 1 to 4 together in the browser.
- `state` and the UI with 64 instrument tracks after steps 1 and 2.
- Steps 5 and 6 in full; only the parts named above were built.
- Other machines and a real audio interface.
