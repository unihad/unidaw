# A green selection of tests counts for the next commit or push

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-24
- **Supersedes in part:** [2026-12-05 Targeted tests on a commit in a branch, the full suite before the push](2026-12-05-targeted-tests-on-commit-full-suite-before-push.md)
  — the stamp: no longer only a green full run, no longer only exactly the same tree
- **Builds on:** [2026-12-24 The full suite runs only at night](2026-12-24-full-suite-only-at-night.md)

## Context

The hooks skipped the tests only after a green full run of exactly the same
state. Commits and pushes now run a selection, which did not count, so the
same state was tested more than once. Two cases from 2026-12-24:

- 403 tests were green at a push (116 min), then the connection to the server
  broke. A second push would have run all of them again.
- 169 tests were green at a commit (58 min). A merge of `main` brought only
  planning files, and the push started 169 tests again.

## Decision

- Every green run of `tests/run.sh` notes the state of the working tree and
  its tests (`tools/suite_stamp.sh`), also a run that only builds.
- **A hook runs nothing if all tests of its selection were already green for
  the same state**, in one run or in several. Some missing: only
  these run (since [2026-12-27](2026-12-27-hooks-run-only-the-missing-tests.md);
  before that the whole selection).
- **The same state**: the trees differ in no file, or only in files that need
  no test run (`tools/hooks/docs_only.sh`).
- A full run covers every selection. A selection without tests (only the
  build) needs any green run of the state.
- Red and aborted runs never count. Neither does a run whose files changed
  meanwhile, or one with `UNIDAW_SKIP_ML`, `UNIDAW_SERIAL` or `UNIDAW_GUIDES`.
- Without playwright a selection skips its browser checks and is still green.
  Such a run no longer counts once playwright is installed.
- Unchanged: the push to `main` always runs the ML separation tests.

## Consequences

- A second try after a broken connection starts no tests.
- The notes are per worktree, the last 20 runs, in its git folder. Another
  worktree with the same state tests again.
- Other skips (no audio device, a missing model) are not noted: a run that
  skipped them counts.
- A test that was green only in the second run
  ([decision](2026-12-24-red-tests-run-once-more.md)) counts as green.
- To run the tests anyway: `bash tests/run.sh` by hand never skips.
- Checked in `tests/check_hooks.sh` and `tests/check_rerun.sh`.
