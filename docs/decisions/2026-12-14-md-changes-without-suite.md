# Changes only to Markdown files run without the test suite

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-14
- **Supersedes:** [2026-10-25 Commits only in todos and docs without the test suite](2026-10-25-doku-commits-ohne-suite.md)
  — that rule stays, the list of paths grows.

## Context

The pre-commit and pre-push hooks skipped the suite only if every changed
file was in the folders `todos` or `docs`. A change to `README.md`, `AGENTS.md`,
`ARCHITECTURE.md` or another `.md` file outside these folders started the
tests: on a branch the targeted tests at the commit and the full suite
(about 22 min) before the push. Such files change no behaviour of unidaw.

A few `.md` files are read by unidaw or the suite:

- `THIRD_PARTY_LICENSES.md` — built into the binary at configure, op
  `about` returns it, `about_flow` compares it.
- `dawd/plugin-profiles/notes/*.md` — plugin profile notes, read at runtime
  (`source/PluginProfiles.cpp`).
- `recipes/` — recipe catalog (`tools/recipes.py`).
- `dawd/ui/vendor/` — files of a bundled UI library.

## Decision

A commit or a push whose changed files are all documentation skips the
suite. Documentation is:

- every file in the folders `todos` and `docs` (as before),
- every `.md` file anywhere in the repo,
- except `THIRD_PARTY_LICENSES.md` and every file under `dawd/` and
  `recipes/` — these still run the tests.

The list lives in one place, `tools/hooks/docs_only.sh`; both hooks use it.
A new `.md` file that unidaw or the suite reads goes into its exceptions.

## Consequences

- A change to `README.md`, `AGENTS.md`, `ARCHITECTURE.md` and the like is
  committed and pushed at once.
- `tests/check_hooks.sh` checks that a commit and a push of only
  `README.md` run no test, and that the exceptions still do.
- The public export check (`export_public_flow`) no longer runs before such
  a push; the export itself (`tools/export_public.sh`) still fails on a
  word of the deny list. This was already so for `docs/`.
