# Producer agent: song goal, references and marks in the project, unidaw measures, the agent speaks up only when switched on

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-11

## Context

The agent in the chat of the Flow UI (decision
[2026-12-06 agent chat](2026-12-06-agent-chat-local-cli.md)) answers when
asked. It shall work towards a goal: a song goal with points, several
reference songs with marked places (also in their stems), marks in the own
song, an assessment of the distance to the goal with next steps, help and
ratings when recording, and hints it gives by itself. Today the references
of a project live in the browser's localStorage, where the agent cannot
read them, and every agent turn costs the user's own model quota. The
whole concept: [producer-agent-concept.md](../producer-agent-concept.md).

## Decision

- **unidaw measures, the agent judges.** What can be measured is an op
  (`measureGoal`, `rateTakes`, the compare ops), deterministic and tested;
  the agent judges the rest, explains and acts. unidaw calls no model.
- **References, reference marks, the song goal and take ratings are
  project files** (`references.json`, `song-goal.json`,
  `take-ratings.json`): no version, no node action, no song undo — like the
  comments on the UI and mixer snapshots. The references move out of the
  browser's localStorage (handed over once when a project opens).
- **Marks in the own song live in the edit** next to the markers, follow
  the time helpers, are an undo step each and book no node action.
- **Every analysis op that takes `file` also takes `reference` + `mark`**
  (or `source`/`start`/`end`), resolved in one place.
- **Hints in two levels**: unidaw's own checks after fixed triggers (take
  finished, playback stopped after a measured section, 60 s quiet after own
  changes, goal point added) show hints in the chat — on by default, no
  model. The agent answers a hint by itself only with the switch "Speak
  up" — off by default, at most one automatic turn per 2 minutes and 20
  per session. Never while playing, recording or while the agent is busy.
- The work is built in eight parts in the order of section 9 of the
  concept.

## Alternatives

- **The agent measures everything itself with the existing ops**, no
  `measureGoal`/`rateTakes`: rejected — every check would be a model turn,
  so no hint without cost, and the results would not be testable in the
  suite.
- **"Speak up" on by default**: rejected — the turns run on the user's own
  CLI account; spending them is the user's choice.
- **Song marks as project notes addressed by section and beat**: rejected
  — they would not follow inserted or deleted time and would not come back
  with undo.

## Consequences

- New ops per part (concept section 4) with UI, test project and guide.
- `measureGoal` and `rateTakes` render the mix; as jobs they must not hold
  the message thread (render in steps like `matchSound`/`tuneSound`).
- The cost of one automatic turn is measured when "Speak up" is built; the
  limits above may change with it (a new decision if so).
