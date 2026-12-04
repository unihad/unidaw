# Decisions about agent-daw live in the repo

- **Status:** accepted
- **Date:** 2026-10-24

## Context

Until 2026-10-23 the decisions about dawd lived in an internal knowledge
store outside the repo. Claude Code has no access to it; agents in the
repo could neither read decisions nor add them.

## Decision

All decisions about agent-daw are recorded in the repo, under
`docs/decisions/` (format in `README.md` there).

## Consequences

- The agent writes new decisions as soon as the maintainer has decided.
- The older decisions stay valid and are listed in `README.md` until a
  repo decision supersedes them.
