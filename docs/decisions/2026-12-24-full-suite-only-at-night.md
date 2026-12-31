# The full suite runs only at night; everything else runs the affected tests

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-24
- **Superseded in part by:** [2026-12-27 A commit runs a few tests, the whole selection runs once before the pull request](2026-12-27-small-commit-selection-before-pull-request.md)
  — a commit runs a small selection; a push whose tests cannot be determined is refused;
  [2026-12-29 A test run by hand chooses its tests like the push](2026-12-29-runs-by-hand-choose-like-the-push.md)
  — which tests `tests/run.sh` takes without `UNIDAW_TESTS`
- **Supersedes in part:**
  - [2026-12-14 The push of a branch runs only the tests its change affects](2026-12-14-push-runs-affected-tests.md)
    — the cases that ran the full suite, and the base tests for a change no
    test covers
  - [2026-12-05 Targeted tests on a commit in a branch, the full suite before the push](2026-12-05-targeted-tests-on-commit-full-suite-before-push.md)
    — the whole suite on a commit on `main` and the full run by hand
  - [2026-12-14 Which tests a change affects](2026-12-14-tests-mapped-to-source-files.md)
    — `full` no longer means "run the full suite"
  - [2026-10-25 ML separation tests before the push](2026-10-25-ml-tests-vor-dem-push.md)
    — `dawd/CMakeLists.txt` no longer counts as ML code

## Context

From 2026-12-15 to 2026-12-24 full suites outside the nightly run took
about 45 % of all test time. Several of them at once slow each other down:
a green full run takes 43 min alone and 64 min next to four or more other
runs (median).

## Decision

- **Only the nightly run on the newest `main` runs the full suite.** No
  hook, no default call and no instruction in the repo starts it, also not
  for a release.
- **Everything else runs the affected tests**: a commit (on a branch and on
  `main`), the push of a branch, `bash tests/run.sh` by hand.
- **If nobody can say which tests are affected, none run.** A file the
  mapping answers with `full` (a central file, a file without a rule)
  selects no tests; the other files of the same change still select theirs.
  The same if `<remote>/main` is unknown, the pushed commit is not `HEAD` or
  the selection fails.
- **The checks and the build always run**, also without tests
  (`UNIDAW_TESTS=none`), so no code that does not build gets through.
- `tests/run.sh` without `UNIDAW_TESTS` takes the tests of the change of
  the working tree against `origin/main`, with uncommitted and untracked
  files (`tools/affected_tests.py --work`). The full suite needs an explicit
  `UNIDAW_TESTS=full`; `tests/run_tests.py` without a selection stops.
- **Before a release the last nightly run is green.** A release starts no
  full suite of its own.
- Unchanged: changes only to docs run nothing, a push to `main` runs the ML
  separation tests, a green full run of exactly the same state counts.

## Consequences

- Accepted risk: a mistake in a central file shows up only after the merge,
  in the nightly run. `main` can be red until the fix.
- A new file without a line in `tests/test_map.txt` no longer stops a push;
  the selection names it on stderr, and `test_map_flow` fails at night.
- `tools/measure_parallel.sh` needs the tests to run in `UNIDAW_TESTS`.
- Checked in `tests/check_hooks.sh` (hooks, `tests/run.sh`, no other script
  asks for the full suite) and `test_map_flow` (the mapping).
