# Every feature ships with a test project and a guided test

- **Status:** accepted (2026-12-04)
- **Date:** 2026-12-04

## Context

Manual checks of a new feature describe the setup in words ("a song with
an audio track with a clip"). Whoever tests has to build that project by
hand first and then find the right controls in the Flow UI.

## Decision

- Every feature that has a manual check comes with a **test project**:
  ready to open in one step, already with the MIDI or audio material and
  the effects/plugins the feature needs. It is built reproducibly from
  the repo, not by hand.
- Once the feature is rolled out, the generated project files are
  deleted. The definition in the repo stays, so the project can be built
  again later (for example for a tutorial).
- The Flow UI can **guide through the test**: it highlights the next
  control to use, says what to do and what to expect, and moves to the
  next step once the step is done.
- Guided steps are a feature for all users, not only for testing: users
  start them to learn how a feature works, and agents send them through
  the API to show a workflow (for example an effect chain) in the UI.
- New features are implemented only after both mechanisms exist.

## Consequences

- The manual check of a feature names its test project and its guided
  steps.
- Guided steps are public: user docs, English texts, an op with an MCP
  entry for agents.
- Audio and MIDI in test projects need a clear license chain, like any
  other material in the repo.
