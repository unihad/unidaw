# The push of a branch runs only the tests its change affects

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-14
- **Supersedes in part:** [2026-12-05 Targeted tests on a commit in a branch, the full suite before the push](2026-12-05-targeted-tests-on-commit-full-suite-before-push.md)
  — the pre-push part for branches other than `main`. The pre-commit part,
  the stamp and the push to `main` stay as they are.
- **Superseded in part by:** [2026-12-24 The full suite runs only at night](2026-12-24-full-suite-only-at-night.md)
  — no case runs the full suite any more;
  [2026-12-25 After a merge of main only the tests of the new code run](2026-12-25-tests-after-merging-main.md)
  — the push after a merge of `main` into a green state
- **Builds on:** [2026-12-14 Which tests a change affects](2026-12-14-tests-mapped-to-source-files.md)

## Context

The pre-push hook required a green full suite (about 22 min) for every
push of a branch: also for a push of fixes after a review and for a push
after `main` was merged into the branch only to keep it up to date. Since
2026-12-14 the full suite runs once a day on the newest `main`, and `tools/affected_tests.py` knows which tests a
changed file affects.

## Decision

- **pre-push, branch other than `main`:**
  - a green full run of exactly the pushed state (stamp,
    `tools/suite_stamp.sh`) counts as before: no suite;
  - otherwise the hook runs the tests of the **change of the branch**:
    the diff from the merge base of `<remote>/main` to the branch — not
    only the new commits, so after merging `main` the push still tests
    what the pull request changes (`tools/hooks/push_tests.py`, which
    calls `tools/affected_tests.py --base <remote>/main`);
  - the ML separation tests are added if the change touches ML code (same
    list as the pre-commit hook);
  - a change no test covers (only files with `none` in
    `tests/test_map.txt`) runs the base tests `health` and
    `treeSeed_fields` — `tests/run.sh` also runs its checks of literals,
    patches and hooks then;
  - the **full suite** as before if the mapping answers `full` (a
    central file, a file without a rule), if `<remote>/main` is unknown
    locally, or if the pushed commit is not `HEAD`;
  - the tests run on the working tree: if it is not the pushed state, the
    push is refused as before.
- Changes only to docs and `.md` files (list in
  `tools/hooks/docs_only.sh`): no suite (as before).
- Push to `main`: the ML separation tests (as before).
- The full suite runs once a day on the newest `main`; a red run is
  reported with its failures.

## Consequences

- A push after a review fix or after merging `main` takes the build plus
  the tests of the change (minutes) instead of about 22 min.
- Risk: a change that breaks a test the mapping does not select reaches
  `main` and shows up in the nightly full run, not before the merge. The
  mapping is conservative (`full` when in doubt) and `test_map_flow`
  keeps it complete.
- `<remote>/main` is the local remote-tracking ref: if it is older than
  the real `main`, the diff is larger and more tests run — never fewer.
- After the change is merged, nothing needs to be installed: the stub in
  `.git/hooks` runs the hook of the checkout.
