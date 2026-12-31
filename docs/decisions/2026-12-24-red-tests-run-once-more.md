# Red tests run once more, only the second result counts

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-24
- **Builds on:** [2026-12-14 The push of a branch runs only the tests its change affects](2026-12-14-push-runs-affected-tests.md)

## Context

Several suites share the machine, and a test can turn red from load alone.
Red runs took 25 % of the test time (2026-12-15 to 2026-12-24): after one red
test the whole selection ran again. The nightly run already repeats only its
red tests.

## Decision

- When a run of `tests/run.sh` is red, it runs the red tests once more on one
  fresh instance, with the tests they need before them
  (`tools/affected_tests.py --tests`). This holds for every run: by hand, in
  the hooks, some tests or the full suite.
- Green in the second run: the run is green (exit 0, a full run gets its
  stamp). Red again: the run is red.
- The names stay visible: a line "Flaky, …" at the end of the output,
  `flakyTests` in the run log; `failedTests` holds what is red in the end.
- No second run if the red tests are not known for sure: a build error, a
  test instance that died, a group without a summary.
- `UNIDAW_RERUN=0` turns it off. The nightly run sets it: it waits for a quiet
  machine before its own second run.

## Consequences

- A test that is red only now and then no longer blocks a commit or a push.
- Risk: a real error that shows only sometimes can pass. `flakyTests` in the
  run log shows which tests come up again and again.
- A run with a real error takes longer by the red tests; a red test that
  builds on the shared song brings the tests before it.
