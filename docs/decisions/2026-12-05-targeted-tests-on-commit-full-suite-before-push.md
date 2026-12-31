# Targeted tests on a commit in a branch, the full suite before the branch is pushed

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-05
- **Supersedes in part:** [2026-10-25 ML separation tests before the push](2026-10-25-ml-tests-vor-dem-push.md)
  for pushes of branches other than `main`; "the hooks are not in the
  repo" there no longer holds.
- **Superseded in part by:** [2026-12-24 The full suite runs only at night](2026-12-24-full-suite-only-at-night.md)
  — commits on `main` run targeted tests too, no full run by hand
- **Superseded in part by:** [2026-12-24 A green selection of tests counts for the next commit or push](2026-12-24-green-selection-counts-for-the-same-state.md)
  — the stamp of a green full run
- **Superseded in part by:** [2026-12-27 A commit runs a few tests, the whole selection runs once before the pull request](2026-12-27-small-commit-selection-before-pull-request.md)
  — which tests a commit runs
- **Superseded in part by:** [2026-12-14 The push of a branch runs only the tests its change affects](2026-12-14-push-runs-affected-tests.md)
  — the pre-push part for branches other than `main`.

## Context

The pre-commit hook ran the whole suite on every commit with code
(about 22 min, group A alone 21.7 min, measured 2026-12-04); the pre-push
hook only the ML separation tests. Features are built on a branch in their
own worktree and reach `main` as a pull request; pushing the branch opens
it.

Measured on the history (79 merged pull requests until 2026-12-05):

- Code commits per pull request: 0.96 on average, at most 2 (68 with one,
  4 with two). Most branches are committed once — the number of full runs
  at commit time is not the main cost.
- 24 times `main` was merged into a branch before its pull request. A
  merge without conflicts runs no pre-commit hook, and the pre-push hook
  ran only the ML tests: the state that went into the pull request was not
  checked as a whole by any hook. A full run by hand before the commit
  plus the full run of the hook tested the same state twice.

## Decision

- **The hooks are in the repo**: `tools/hooks/pre-commit`,
  `tools/hooks/pre-push`. `tools/install_hooks.sh` puts a stub per hook into
  the shared hooks folder (`.git/hooks`, valid for all worktrees); the stub
  runs `tools/hooks/<hook>` of the checkout that commits or pushes, so every
  branch uses its own version. A checkout without `tools/hooks` runs the
  hook installed before (`<hook>.legacy`). `tools/worktree_setup.sh` calls
  the install script; it is idempotent.
- **Stamp of a green full run**: `tests/run.sh` without `UNIDAW_TESTS`,
  `UNIDAW_SERIAL` and `UNIDAW_SKIP_ML` notes the tree of the working tree
  (tracked and untracked files) as green when all tests pass and the tree
  did not change during the run (`tools/suite_stamp.sh`; file
  `unidaw-suite-green` in the git folder of the worktree).
- **pre-commit**:
  - only `todos` and `docs`: no suite (as before);
  - the staged state carries the stamp: no suite;
  - on `main` or without a branch: the whole suite as before (without ML
    code without the ML tests);
  - on any other branch: **targeted tests** only
    (`tools/hooks/commit_tests.py`): `health`, `treeSeed_fields`, every
    test in `tests/run_tests.py` whose code the commit changes (since
    2026-12-14 also the tests the mapping of source files selects:
    [decision](2026-12-14-tests-mapped-to-source-files.md)), the names
    in `UNIDAW_COMMIT_TESTS` (comma-separated, set by whoever commits —
    the tests the feature is about), and the ML tests with ML code.
- **pre-push**:
  - only `todos` and `docs`: no suite (as before);
  - a branch other than `main`: the **full suite** (ML tests included)
    must be green for the pushed state. The stamp counts; otherwise the
    hook runs the full suite, if the working tree is the pushed state, and
    refuses the push if it is not. Red blocks the push — and with it the
    pull request.
  - `main`: the ML separation tests as before.
- Way of working on a branch: commit as often as needed (targeted tests);
  when done, merge `main`, commit, `bash tests/run.sh` (full, stamps the
  state), then push / open the pull request — the push then needs no
  second run.

## Consequences

- A commit of code on a branch takes the build plus a few tests (minutes)
  instead of the whole suite.
- Every state that goes into a pull request had one green full run,
  including the state after merging `main` — before, that state was not
  checked by a hook.
- Risk: a change that breaks a test of another feature shows up only
  before the push, not at the commit. The way back is the same branch:
  fix, commit, full run again. `UNIDAW_COMMIT_TESTS` lets a commit
  include tests that are known to be close.
- Every push of a branch with new code needs a full run (about 22 min),
  also a push of fixes after a review. A push that runs the suite in the
  hook takes that long; tools with a time limit on the push should run
  `bash tests/run.sh` before.
- After the change of this decision is merged, `tools/install_hooks.sh`
  has to run once in the main checkout.
