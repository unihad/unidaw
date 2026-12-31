# The hooks run only the missing tests, and a merge of main keeps the green ones

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-27
- **Supersedes in part:**
  - [2026-12-24 A green selection of tests counts for the next commit or push](2026-12-24-green-selection-counts-for-the-same-state.md)
    — "One test missing: the whole selection runs"
  - [2026-12-25 After a merge of main only the tests of the new code run](2026-12-25-tests-after-merging-main.md)
    — which tests a green run after a merge notes

## Context

Two gaps made the hooks run tests again that were already green, measured on
2026-12-27:

- One test of 70 was missing for the pushed state, and all 70 ran.
- A branch merged `main` three times, each time with a green merge commit. The
  selection was not smaller than the usual one, so the commit noted only its
  own tests and those of the branch were lost. The push started 204 tests.

## Decision

- **The commit and the push hook run only the tests of the selection that are
  not noted as green for this state**, with what they need before them
  (`tools/affected_tests.py --tests`: the base tests, the chain). A name that
  tool does not know: the whole selection.
- **A green run after a merge of `main` keeps the green tests of the branch**,
  also if the selection did not get smaller. A test is kept if
  - it was noted as green for a state of the branch before a merge of `main`,
    and
  - nothing new since that state affects it, or the run has it.
- The conditions of 2026-12-25 stay: only merges of `main` count, and a file
  changed by hand since that state that could affect any test (`full` in
  `tests/test_map.txt`) keeps nothing.
- A red test or one that never ran is never kept. A red run notes nothing.
- If a hook has nothing to run after a merge, it notes the kept tests too.
- Which tests a merge selects is unchanged. `bash tests/run.sh` by hand still
  runs its whole selection.

## Consequences

- The two examples, replayed with the new rules: 3 instead of 70 tests (the
  missing one and the two base tests), and 0 instead of 204.
- The risk is that of 2026-12-25: code of the branch and code from `main` can
  break together in a test that neither side selects. The nightly full run
  finds that.
- Code: `tools/suite_stamp.sh missing`, `still_green` in
  `tools/hooks/merge_tests.py`. Checked in `tests/check_hooks.sh`.
