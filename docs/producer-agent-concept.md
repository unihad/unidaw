# Producer agent: song goal, references, marks and hints — concept

Status: concept, accepted with
[decision 2026-12-11 producer agent](decisions/2026-12-11-producer-agent-goal-references-hints.md).
The features below are built one by one; each part names its ops, data,
UI and test. Details that the concept leaves open are settled when the
part is built (agent log of the work, small API decisions).

## 1. What the user can do

The agent in the chat (section "Agent chat" in `ARCHITECTURE.md`) answers
today when asked. The producer agent works towards a goal:

1. The user and the agent write down what the song should become: a
   **song goal** made of points ("chorus as loud and wide as reference A",
   "bass plays eighths like in the drop of reference B", "verse sounds
   emptier than the chorus").
2. The project holds **several reference songs** (mix and stems) — not one
   file per call.
3. The user **marks places** in a reference or one of its stems ("the drop
   should hit like this") and **in the own song** (time range, tracks,
   note) and gives a mark to the agent as the subject of the next step.
4. At any time **"Assess"** shows per goal point how far the song is from
   it (measured where possible) and suggests next steps.
5. When **recording** audio or MIDI the agent prepares the take, rates the
   takes per lane and range, names the best lane per range and the places
   to redo.
6. The agent **speaks up by itself** at fixed triggers, with hints that
   lead to the goal; the user can turn this off.

## 2. What exists and what is missing

| Building block | Today | Missing for the producer agent |
| --- | --- | --- |
| Agent chat | local CLI with the unidaw MCP server, one process per chat (Claude Code) or per message (OpenCode); `agentSend {text, context?}`; changes per step with "Undo this step"; producer part in the system prompt (`ops/Agent.cpp`) | the agent knows no goal; it only speaks after a message |
| Reference | Reference panel (`#refStrip`): one active file per project, its path, the earlier files and the range (source, start/end, bpm, first downbeat, parts from Structure) in the **browser's localStorage** (`refKey`, `refFilesKey`, `refRangeKey` in `flow.html`) | the agent cannot read which references the project has; another browser or cleared browser data loses them; no notes on a range |
| Stems of a reference | `separateStems {file}` caches them under `<config>/stems/<file range>/` | the project does not know which stems belong to which reference |
| Comparison | `compareReference`, `compareStems`, `compareVoice`, `compareDrums`, `analyze`, `detectTempo`, `detectKey`, `analyzeStructure` — all with `file` + `start`/`end` (+ `bpm`/`firstDownbeat`) | a short way to say "reference A, mark 2" |
| Places in the song | sections (time ranges), markers (points in time, `DAWDMARKERS` in the edit, follow the time helpers) | a time range across tracks with a note that is not a section |
| Takes | lanes per take, `lastTake`, `laneActive`, `compLane` per range; MIDI takes are also rendered to WAV at stop | a rating per lane and range |
| Project notes | `ui-comments.json`, `mix-snapshots.json`: per project, no version, no node action, no song undo | — (the pattern is reused) |

## 3. Principles

- **unidaw measures, the agent judges.** Everything that can be measured
  is an op in unidaw: deterministic, tested in the suite, free of model
  costs. The agent reads the numbers, judges what cannot be measured
  (style, "emptier", "hits harder"), explains and acts. unidaw still calls
  no model itself (decision
  [2026-12-06 agent chat](decisions/2026-12-06-agent-chat-local-cli.md)).
- **Everything in the project, nothing in the browser.** References, marks
  and the goal live in files of the project folder, so the agent, a second
  window and a restart see the same. What the browser keeps is view state
  only (which reference is shown, which range is selected).
- **Notes about the project, not song edits.** References, reference
  marks, the goal and take ratings change no sound: no version, no node
  action, no song undo — like the comments on the UI and mixer snapshots.
  The UI offers Undo in the status line after a delete. Exception: marks in
  the own song (section 4.3) live in the edit so they move with the time.
- **One way for user and agent.** Every op has its control in the Flow UI
  and every UI action is an op the agent can call. Each part brings a test
  project and a guide (decision
  [2026-12-04](decisions/2026-12-04-testprojekt-und-gefuehrter-test-je-feature.md)).
- **No audio leaves the computer.** The agent CLI gets op results (numbers,
  names, notes), never audio. The block for folders without analysis
  (`sampleLibraries {noAnalysis}`, `blockedFileError`) applies to
  references like to any analysis file.

## 4. Data model

### 4.1 References — `<project>/references.json`

```json
{
  "format": "unidaw-references", "version": 1, "next": 4,
  "references": [
    { "id": "r1", "name": "Reference A", "file": "/abs/path/song.flac",
      "added": "2026-12-11T10:00:00Z",
      "grid": { "bpm": 124, "firstDownbeat": 0.42, "beatsPerBar": 4 },
      "parts": [ { "start": 30.1, "end": 61.0, "label": "chorus" } ],
      "stems": { "vocals": "…/vocals.wav", "bass": "…", "drums": "…", "other": "…" },
      "marks": [
        { "id": "m3", "source": "drums", "start": 62.0, "end": 70.0,
          "note": "the drop should hit like this", "created": "…" } ] } ]
}
```

- `id` `r<N>` and `m<N>` are never given to another one (`next` counts both;
  Undo of a remove brings the old id back); `name`
  unique in the project without case, at most 60 characters; `note` at
  most 2000 characters.
- `file` stays where it is (upload in `media/`, captured songs in
  `<config>/references/`, any other path); a missing file is marked
  `missing` like a missing media file, nothing is copied.
- `stems` is filled once `separateStems` has run for the whole file (the
  cache stays where it is); `source` of a mark is `mix` or a stem name.
- `grid` and `parts` come from Tempo and Structure in the Reference panel
  (today in localStorage) and are what every grid-based op takes.
- Migration: when a project opens and has no `references.json`, the Flow
  UI hands its localStorage entries for this project over once
  (`addReference` per file, range as `grid`/`parts`).

**Ops** (family session, guard `no tree`, read-only ones with
`mutating: false`):

- `listReferences` — the list with marks, `missing`, `stems` (yes/no per
  stem).
- `addReference {file, name?}`, `updateReference {reference, name?, grid?,
  parts?}`, `removeReference {reference}` (`reference` = id or name).
- `setReferenceMark {reference, source?, start, end, note}` (new) or `{id,
  source?, start?, end?, note?}` (change); `deleteReferenceMark {id}`.
- **Source shorthand for the analysis ops**: every op that takes `file`
  also takes `reference` (+ `mark` or `source`/`start`/`end`) — resolved to
  file or stem file, range and grid in `ops/AnalysisSource.*`, the place
  where the analysis ops already resolve their source and grid. Example:
  `compareReference {reference: "Reference A", mark: "m3", section:
  "Chorus"}`.

### 4.2 Song goal — `<project>/song-goal.json`

```json
{
  "format": "unidaw-song-goal", "version": 1, "next": 5,
  "summary": "Dark club track, chorus lifts like Reference A",
  "points": [
    { "id": "g1", "text": "Chorus as loud and wide as Reference A",
      "measure": { "op": "compareReference", "against": { "reference": "r1", "mark": "m3" },
                   "on": { "section": "Chorus" }, "metrics": ["lufs", "width"],
                   "tolerance": { "lufs": 1.0, "width": 0.1 } } },
    { "id": "g2", "text": "Verse feels emptier than the chorus" } ],
  "assessments": [
    { "at": "…", "version": 412, "node": "n7", "by": "agent",
      "points": [ { "id": "g1", "status": "close", "metrics": { "lufs": -1.6, "width": 0.04 },
                    "note": "chorus 1.6 LU quieter" },
                  { "id": "g2", "status": "unknown", "note": "…" } ],
      "next": [ { "text": "Raise the chorus bus by 1.5 dB", "point": "g1" } ] } ]
}
```

- A point **with `measure`** is checked by unidaw: op (one of the compare
  and describe ops), what it compares against (reference, mark, song mark,
  section), where in the song (`section`, `songMark`, `track`), which
  metrics and their tolerance. A point **without** is judged by the agent
  alone.
- `status`: `met` (all metrics inside the tolerance), `close` (inside
  twice the tolerance), `far`, `unknown` (not measurable, or the agent did
  not judge it).
- `assessments` keeps the last 20, so the UI can show the way to the goal
  (version and node say which state was assessed).

**Ops**:

- `songGoal` (read), `setSongGoal {summary}`, `setGoalPoint {text,
  measure?}` / `{id, text?, measure?}`, `deleteGoalPoint {id}`.
- `measureGoal {points?, node?}` — runs the `measure` of each point and
  returns metrics and status, read-only. It renders the mix, so it runs as
  a job (`jobStatus`) like `separateStems` when the song is longer than a
  few seconds; the render is synchronous on the message thread today
  (`ARCHITECTURE.md`, family processing), so a job must render in steps
  like `matchSound`/`tuneSound`.
- `saveAssessment {points: [{id, status, note}], next: [{text, point?}]}`
  — the agent stores its judgement; unidaw adds the measured metrics of the
  same version.

### 4.3 Marks in the own song — in the edit

A song mark is a time range with optional tracks and a note ("bass too
busy here"). It lives in the edit next to the markers (`DAWDSONGMARKS`) and
follows the time helpers like markers (`markersFollowTime`): inserting
shifts it, deleting a time range shortens it (or removes it when it lies
inside), copying a section copies it. So it
is per node and comes back with undo.

- Ops `addSongMark {start, end | section, tracks?, note, kind?}`,
  `updateSongMark {id, …}`, `deleteSongMark {id}` (family section);
  `state.songMarks`. `kind`: `note` (default) or `redo` (set by the take
  rating, section 4.4).
- An undo step each (`isUndoableOp`), **no node action**: a note does not
  change the sound, so the auto-branch makes no node for it.
- "Give to the agent": the UI sends `agentSend {text, context: "Song mark
  <id>: <start>–<end>, tracks …, note …"}` — the context already exists;
  the agent reads the details with `state {only: ["songMarks"]}`.
- Built 2026-12-11 (`ARCHITECTURE.md`, song marks for the agent): ids
  `sm<N>`, note optional; the gesture is Shift+drag in the ruler (or a
  selected section) and `+ Mark` in the row "Marks" under the sections;
  "Give to agent" makes the mark the subject of the next chat message.

### 4.4 Take ratings — `<project>/take-ratings.json`

- `rateTakes {track, section? | start?/end?, against?}` — read-only, a
  job. Per lane of the track and per range (bar, or section without a
  grid): timing against the grid, pitch and tuning, level and clipping,
  and with `against` (goal point, reference mark, song mark) the distance
  from `compareVoice`/`compareDrums`. MIDI takes: notes directly
  (`clipNotes`) plus the WAV rendered at stop.
- Reply and file: per lane a score (0–100) and per range the best lane and
  ranges to redo; stored with the version and the clip ids of each lane,
  so the UI marks a rating as old once a lane changed.
- "Comp the best" is `compLane` per range — the existing op, one undo
  step; "Mark to redo" makes song marks of `kind: redo`.
- Which metrics weigh how much is settled when the part is built, from
  measurements on test takes; the concept fixes only the shape.
- Built 2026-12-12 (`ARCHITECTURE.md`, take ratings): per bar timing,
  pitch (audio), clipping, gaps and MIDI notes no other take plays, with
  the weights there; `against` is a goal point with a reference or a
  reference (+ mark, source) and adds compareVoice/compareDrums per take.
  It reads the takes clip by clip without a render of the mix, so it runs
  without a job (seconds for a song). "Comp the best" is `compLane
  {ranges}` (one undo step); "Mark to redo" a `batch` of `addSongMark
  {kind: redo}`. The UI shows it in the take heads and the comping bars,
  the star in the track head opens the card.

## 5. Recording with the agent

1. **Prepare** ("Record the bass for the chorus", or the button "Prepare
   take" on an armed track): the agent arms the track (`armTrack`), sets
   the loop on the section (`loop`), checks the input level (`inputLevel`)
   and says what to play — from the goal point or a reference mark (e.g.
   `describeVoice {reference, mark, source: "bass"}`: notes, rhythm,
   articulation).
2. **Record**: no agent turn while recording (the CLI would only cost and
   disturb).
3. **After stop**: trigger "take finished" (section 6) → `rateTakes` on
   the new take; the hint names score, best lane per range and the places
   to redo; with "speak up" on, the agent says what to change in the next
   take.
4. **Comp**: "Comp the best" (user or agent) → `compLane` per range; the
   places to redo stay as song marks until deleted.

Built 2026-12-13 (`ARCHITECTURE.md`, recording with the agent): "Prepare
take" sits next to the arm button of an armed track and asks the agent,
which uses the existing ops (no new op). The trigger "take finished" and
the `hint` event of the chat are built with this part; part 8 adds the
other triggers and "speak up".

## 6. When the agent speaks by itself

Two levels, because every turn of the agent CLI costs the user's model
quota and time, while unidaw's own checks cost only CPU:

**Level 1 — hints from unidaw (no model, on by default).** After a trigger
unidaw runs the cheap checks and puts a `hint` event into the chat when a
status changes; the hint has "Ask the producer" (sends it to the agent with
the hint as context) and "Dismiss".

| Trigger | Check | Hint when |
| --- | --- | --- |
| take finished (record stop) | `rateTakes` on the new take | always (score, best lane, places to redo) |
| playback stopped after a section with a measured goal point was played to its end | `measureGoal` of the points on that section | a status changed against the last assessment |
| 60 s without a song change after own (not agent) changes | `measureGoal` of the points whose `on` the changes touched | a status changed |
| goal point added or its `measure` changed | `measureGoal` of that point | always (first status) |

Never while playing or recording, never while the agent is busy, at most
one check at a time; a user action cancels a running check job. No hint
for the same point with the same status twice.

**Level 2 — the agent speaks up (model, off by default).** Switch "Speak
up" in the goal panel, stored in `song-goal.json`. With it on, a level-1
hint becomes a message to the agent (`agentSend` with context "Hint:
…"), and the agent answers in the chat. Limits: one automatic turn per
hint, at most one per 2 minutes, at most 20 per session (both shown in the
panel), only when the chat is started. Why off by default: the turns run
on the user's own CLI account; the user should decide to spend them.

**Costs of the local CLI** (measured 2026-12-14 on the test project
`goal-hints` with Claude Code, its default model): Claude Code keeps one
process per chat, so an automatic turn adds one turn to that session; it
took 3.4–5.4 s (5.8–8.9 s from the change to the answer with a 2 s quiet
time) and 26–31k input tokens read from the cache, 2.3–2.5k written to
it and 230–500 output tokens. OpenCode starts one process per message and
reports no tokens to unidaw. Small enough for the limits above to stay:
at most 30 turns an hour by the gap, 20 a session in all. The panel shows
the cost of the last automatic turn.

## 7. Flow UI

- **Goal panel** — new component `goal` in `COMPONENTS` (right column next
  to Reference, on the phone in the side panel): summary, points with a
  status dot and the last metrics, "Assess" (starts the agent if needed
  and sends "Assess the song against the goal"; the result shows in the
  panel from `saveAssessment`, not only in the chat), next steps with "Do
  it" (sends the step to the agent), switch "Speak up" with the counters.
- **Reference panel**: a list of the project's references instead of one
  file (`#refPick` becomes the list, Load… adds), per reference its marks
  (source, range, note, "Give to agent", Delete); "Mark" saves the current
  range of the panel with a note. Tempo and Structure write `grid` and
  `parts` into the project.
- **Timeline**: song marks as bands below the ruler (colour by kind),
  "Mark" on a range selection (selected section or a drag in the ruler
  with a modifier, settled when built), a click on a band opens note,
  tracks, "Give to agent", Delete.
- **Take bars** (comping): a score per lane, places to redo hatched,
  "Comp the best" in the track's lane menu.
- **Chat**: `hint` events with "Ask the producer" and "Dismiss".

## 8. Agent instructions

The system prompt (`ops/Agent.cpp`) gets two sentences: read `songGoal`
right after `state`; refer to goal points, references and marks by id and
name; after measuring, store the judgement with `saveAssessment`. All
details come from `unidaw_ops`, so the prompt stays short.

## 9. Order of the parts

| # | Part | Builds on |
| --- | --- | --- |
| 1 | Several references in the project (4.1 without marks, migration from localStorage, source shorthand) | — |
| 2 | Marks in references and their stems (4.1 marks) | 1 |
| 3 | Marks in the own song, give to the agent (4.3) | — |
| 4 | Song goal in the project, goal panel without Assess (4.2 without `measureGoal`/assessments) | 1, 2, 3 for `against`/`on` |
| 5 | Assess the distance to the goal, next steps (`measureGoal`, `saveAssessment`, "Assess") — built 2026-12-12 (`ARCHITECTURE.md`, song goal in the project) | 4 |
| 6 | Rate takes, best lane, places to redo (4.4) | 3 (redo marks) |
| 7 | Recording with the agent (section 5) — built 2026-12-13 (`ARCHITECTURE.md`, recording with the agent): Prepare take through the agent, the trigger "take finished" with its hint in the chat | 6 |
| 8 | Hints by unidaw and "speak up" (section 6), measured costs — built 2026-12-14 (`ARCHITECTURE.md`, song goal in the project) | 5, 6 |

The planned parts fit this cut; part 5 also builds `measureGoal`, part 8
also measures the cost of an automatic turn.

## 10. Open points (settled when building the part)

- ~~Metrics and weights of `rateTakes` (from test takes)~~ — settled with
  part 6 (`ARCHITECTURE.md`, take ratings).
- ~~Gesture to mark a range in the ruler~~ — settled with part 3: the
  existing Shift+drag selection of the ruler (or the selected section),
  then `+ Mark`.
- ~~Whether `measureGoal` can render in steps off the message thread or
  needs the step pattern of `matchSound`~~ — settled with part 5: the
  step pattern on the message thread, one goal point per step (the
  engine is not thread-safe); `node` is left out (it measures the open
  node and names it), `by` is always `agent` (the UI asks the agent).
