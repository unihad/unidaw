# A commit runs a few tests, the whole selection runs once before the pull request

- **Status:** valid (with the approval of the PR)
- **Date:** 2026-12-27
- **Superseded in part by:** [2026-12-29 The push of a branch runs the direct tests and at most 30 random ones](2026-12-29-push-runs-direct-and-random-tests.md)
  — point 2: the push no longer runs the whole selection
- **Supersedes in part:**
  - [2026-12-24 The full suite runs only at night](2026-12-24-full-suite-only-at-night.md)
    — a commit runs all affected tests; a push goes through with only the
    build if `<remote>/main` is unknown, the pushed commit is not `HEAD` or
    the selection fails
  - [2026-12-05 Targeted tests on a commit in a branch, the full suite before the push](2026-12-05-targeted-tests-on-commit-full-suite-before-push.md)
    — which tests a commit runs, the ML tests on a commit
  - [2026-12-25 After a merge of main only the tests of the new code run](2026-12-25-tests-after-merging-main.md)
    — which tests a merge commit runs

## Context

From 2026-12-24 to 2026-12-27 runs of 60 or more tests took 6740 of 11196
minutes of test time (without the nightly runs). The affected tests ran at
every commit and again before the push.

## Decision

1. **Commit: a few tests.** `health`, `treeSeed_fields`, the tests whose own
   code the commit changes, the names in `UNIDAW_COMMIT_TESTS`, and the tests
   that belong **directly** to the changed code (rule below). None: only the
   checks and the build.
2. **Push of a branch (it opens the pull request): the whole selection**, as
   before, for exactly the state that is pushed. Tests already green for this
   state do not run again. Red blocks the push. **If the selection cannot be
   determined, the push is refused**: `<remote>/main` unknown, the pushed
   commit is not `HEAD`, or the tool fails.
3. **At night: the full suite**, unchanged.

**A merge of `main` follows the same stages.** The merge commit runs the
direct tests of what was changed by hand in it (solved conflicts), not of
what `main` brought. The push then has the tests for the new code from `main`,
by the rule of 2026-12-25. A test of the branch that something from `main`
touches is no longer green after the merge commit and runs at the push.

### The rule for "directly"

`tools/affected_tests.py --direct` goes the same ways from a changed file to
tests as the whole selection, but **a way counts only if it leads to at most
5 tests** (`DIRECT`). A way to more tests says little about each of them.

| Way | Counts |
|---|---|
| Test name in `tests/test_map.txt`, the walk through one guide, a new built-in plugin | always |
| Code: the ops the changed lines reach (more than 5 ops: only those whose handler has a changed line) | the tests with the op in their name; all tests that name the op, if at most 5 |
| Code and Flow UI: a string or id in the changed lines | the tests of the whole selection that name it, if at most 5 |
| Tests that name the file, `names:`, `like:` | if at most 5 |
| `tests/run_tests.py` | the changed tests, not those that use a changed helper |

The ML tests and the walk through all guides run at a commit only if they
changed themselves.

## Consequences

- A mistake in another feature shows up at the push, not at the commit. The
  way back is the same branch: fix, commit, push again; only the tests that
  are not green for the new state run.
- `bash tests/run.sh` by hand still runs the whole selection. It is not
  needed before a commit or a push.
- `git push --no-verify` goes around the hook, as before.
- Code: `tools/affected_tests.py --direct`, `tools/hooks/commit_tests.py`,
  `tools/hooks/pre-push`. Checked in `tests/check_hooks.sh` (the stages) and
  `test_map_flow` (the rule).
