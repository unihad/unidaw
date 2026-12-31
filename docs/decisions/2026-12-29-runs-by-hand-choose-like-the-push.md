# A test run by hand chooses its tests like the push

- **Status:** valid (with the approval of the PR)
- **Date:** 2026-12-29
- **Supersedes in part:**
  - [2026-12-24 The full suite runs only at night; everything else runs the affected tests](2026-12-24-full-suite-only-at-night.md)
    — which tests `tests/run.sh` takes without `UNIDAW_TESTS`
  - [2026-12-25 After a merge of main only the tests of the new code run](2026-12-25-tests-after-merging-main.md)
    — which tests such a run takes after a merge of `main`
- **Builds on:** [2026-12-29 The push of a branch runs the direct tests and at most 30 random ones](2026-12-29-push-runs-direct-and-random-tests.md)

## Context

The push of a branch runs the direct tests and at most 30 random ones.
`bash tests/run.sh` without `UNIDAW_TESTS` still ran every affected test, for a
wide change more than a hundred.

## Decision

- **`bash tests/run.sh` without `UNIDAW_TESTS` uses the rule of the push**: the
  direct tests, the ML tests if ML code changed, and at most 30 random ones of
  the other affected tests. Uncommitted and untracked files count.
- **The same state gets the same tests as the push**, also if it is committed
  in between. What was green by hand does not run again at the push.
- **While `main` is being merged and after it** only the change of the branch
  counts. Tests of the branch that were green before the merge and that nothing
  new affects stay green and fall out. The run adds no tests for what `main`
  brought alone and does not make up for tests that were not chosen before. So
  it is never larger than the choice of the push for that state.
- **The output says** how many tests are direct, how many are random and how
  many affected tests do not run.
- **Only tests that ran are noted as green** — plus those that stay green over
  a merge of `main`, as before.

Unchanged: a selection of your own (`UNIDAW_TESTS=a,b`), `full`, `none`, `ui`,
the commit and the nightly run.

## Consequences

- To run every affected test by hand, name them:
  `UNIDAW_TESTS="$(python3 tools/affected_tests.py --work origin/main)" bash tests/run.sh`.
- A mistake in a test that was not chosen shows up only at night, as with the push.
- One code for both: `tools/hooks/push_tests.py` reads the working tree. The
  push hook calls it only if that is the pushed state. `merge_tests.py --push`
  is gone, its rule is the only one now. Checked in `tests/check_hooks.sh`.
