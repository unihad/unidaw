# After a merge of main only the tests of the new code run

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-25
- **Superseded in part by:** [2026-12-27 A commit runs a few tests, the whole selection runs once before the pull request](2026-12-27-small-commit-selection-before-pull-request.md)
  — which tests a merge commit runs;
  [2026-12-29 The push of a branch runs the direct tests and at most 30 random ones](2026-12-29-push-runs-direct-and-random-tests.md)
  — which tests a push runs after a merge;
  [2026-12-29 A test run by hand chooses its tests like the push](2026-12-29-runs-by-hand-choose-like-the-push.md)
  — the same for a run by hand
- **Supersedes in part:** [2026-12-14 The push of a branch runs only the tests its change affects](2026-12-14-push-runs-affected-tests.md)
  — the push after a merge of `main` no longer tests the whole change of the
  pull request again
- **Builds on:** [2026-12-24 A green selection of tests counts for the next commit or push](2026-12-24-green-selection-counts-for-the-same-state.md)

## Context

A merge of `main` into a branch that was already green started all tests of
the branch again as soon as `main` brought code. Example from 2026-12-25: a
conflict only in a document, a few source files from `main`, 281 tests. Two
runs of that size took 43 and 47 min on the same day.

## Decision

- If the state of the branch before the merge of `main` was noted as green,
  the commit hook, the push hook and `bash tests/run.sh` select:
  - the tests of everything new since that state: what `main` brought, and
    what was changed by hand while solving a conflict or later;
  - the tests of the branch that were not green before the merge.
- **The smaller selection wins.** If `main` brought more tests than the
  branch itself has, the tests of the branch run, as before.
- **Not green before: the selection as before.** The same goes for a merge of
  another branch than `main`, and when a file changed by hand since then could
  affect any test (`full` in `tests/test_map.txt`).
- Only files that need no test run (`tools/hooks/docs_only.sh`) came in: no
  tests.
- A green run of the smaller selection notes all tests of the branch as green
  for the new state, so the next merge of `main` starts from there. Since
  [2026-12-27](2026-12-27-hooks-run-only-the-missing-tests.md) a green run of
  the usual selection keeps the green tests of the branch too.

## Consequences

- The example above runs 113 instead of 281 tests.
- Risk: code of the branch and new code from `main` can break together in a
  test the smaller selection does not have. The nightly full run finds that,
  not the push. A central file from `main` selects no tests either.
- Selection: `tools/hooks/merge_tests.py`. Checked in `tests/check_hooks.sh`.
