# The push of a branch runs the direct tests and at most 30 random ones

- **Status:** valid (with the approval of the PR)
- **Date:** 2026-12-29
- **Supersedes in part:**
  - [2026-12-27 A commit runs a few tests, the whole selection runs once before the pull request](2026-12-27-small-commit-selection-before-pull-request.md)
    — point 2: the push runs the whole selection
  - [2026-12-25 After a merge of main only the tests of the new code run](2026-12-25-tests-after-merging-main.md)
    — which tests a push runs after a merge of `main`
- **Extended by:** [2026-12-29 A test run by hand chooses its tests like the push](2026-12-29-runs-by-hand-choose-like-the-push.md)
- **Builds on:** [2026-12-27 The hooks run only the missing tests, and a merge of main keeps the green ones](2026-12-27-hooks-run-only-the-missing-tests.md)

## Context

From 2026-12-27 17:00 to 2026-12-29 09:30 the hooks ran 144 times. 26 of these
runs had more than 100 tests. They took 1858 of 2648 minutes, 62 to 72 min each
on average, and all 26 were green. Runs with 11 to 40 tests took 10 min.

## Decision

The push of a branch runs

1. **always the tests that belong directly to the change of the whole branch**
   (`tools/affected_tests.py --direct`, the rule of 2026-12-27), and the ML
   tests if ML code changed;
2. **at most 30 of the other affected tests, chosen at random.** If there are
   not more than 30, all of them run.

- **The same state always gets the same tests.** The choice depends only on
  the content of the files that need a test run; a change of todos, docs or
  `.md` files does not change it. So a red run can be repeated.
- **Not in the random part:** the ML tests and the walk through all guides
  (`guides_all_flow`). They are slow and run only if they belong directly to
  the change. The walk through one changed guide is a direct test.
- A test that needs others before it (`CHAIN_TESTS`) counts together with
  them. If they do not fit into the 30, it is not chosen.
- **The push says** how many tests are direct, how many are random and how
  many affected tests do not run.
- **Only tests that ran are noted as green.**
- **After a merge of `main`** the same rule holds for the new state. Tests of
  the branch that were green before and that nothing new affects stay green and
  do not run again. The push does not make up for the tests that were not
  chosen before, and it adds none for what `main` brought alone.
- **After a red test**: the corrected code is a new state and gets another
  choice. So run the red tests by hand after the correction
  (`UNIDAW_TESTS=<names> bash tests/run.sh`).

Unchanged: the commit, the full suite at night, the release rule, a refused
push if the tests cannot be determined. If a task asks for certain tests,
whoever works on it runs them all by hand.

## The price

A mistake in a test that was not chosen shows up only at night, when it is
already on `main`. Until it is corrected, other branches can take it over.

## After a red night

The nightly run repeats red tests once on a quiet machine, so what is left is
most likely a real mistake. To find the merge that caused it:

1. The range: from the state of the last green night to the state of the red
   one.

   ```
   git log --first-parent --merges --oneline <green>..<red>
   ```

2. Candidates first: the merges whose change affects the red test. For each
   merge, look for the name of the test in

   ```
   git diff --name-only <merge>^1 <merge> | xargs python3 tools/affected_tests.py --explain
   ```

   A file marked `full` could affect any test, so such a merge is a candidate too.
3. Prove it: run only the red tests in a separate worktree, on the candidate
   and on its first parent. Red on the merge and green before it: found.

   ```
   UNIDAW_TESTS="$(python3 tools/affected_tests.py --tests <red tests>)" bash tests/run.sh
   ```

4. No candidate fits: `git bisect start --first-parent <red> <green>` with the
   same command.
5. Correct the cause on a new branch. If that takes long and the mistake
   disturbs others, revert the merge first. If the red test was missing in the
   selection of the merge, add it to `tests/test_map.txt`.

## Consequences

- A push runs the direct tests and up to 30 more instead of up to several
  hundred.
- Over many pushes the random part still reaches every affected test now and
  then.
- Code: `tools/hooks/push_tests.py`, `tools/hooks/merge_tests.py`,
  `tools/hooks/pre-push`. Checked in `tests/check_hooks.sh`.
