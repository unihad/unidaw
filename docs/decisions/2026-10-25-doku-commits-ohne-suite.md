# Commits only in `todos` and `docs` without the test suite

- **Status:** superseded by [2026-12-14 Changes only to Markdown files run without the test suite](2026-12-14-md-changes-without-suite.md)
- **Date:** 2026-10-25

## Context

The pre-commit hook (`.git/hooks/pre-commit`, local only) runs
`tests/run.sh` on every commit: build and the whole suite, about 15
minutes (181 tests, one dawd instance, one after another). Since
2026-10-20, 53 of 156 commits in main changed no code, only todos or docs.

## Decision

If a commit only changes files under `todos` (internal planning) and `docs`, the hook skips
the suite. Every other commit still runs the whole suite.

## Consequences

- Todo and decision commits are done at once.
- The hook is not in the repo; a new clone needs it by hand.
