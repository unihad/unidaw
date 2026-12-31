# A large selection of tests runs in two groups

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-24
- **Builds on:** [2026-10-25 Suite in parallel on two dawd instances](2026-10-25-suite-parallel.md)

## Context

Commits and pushes run a selection of tests, never the full suite
([decision](2026-12-24-full-suite-only-at-night.md)). Only the full suite
ran in two groups. A selection ran on one instance, also with 403 of about
410 tests.

## Decision

- `tests/run.sh` runs a selection in the groups A and B when it has
  **30 tests or more** and tests of both groups. `SPLIT_MIN` in
  `tools/affected_tests.py`; `--groups a,b` prints 1 or 2.
- Smaller selections stay on one instance.
- `UNIDAW_SERIAL=1` keeps every run on one instance, as before.
- Nothing else changes: each group runs its tests in suite order, the tests
  that need earlier ones (`CHAIN_TESTS`) are all in group A, as are the ML
  and the MIDI tests. The machine-wide locks, the second run of red tests and
  the run log work as with the full suite.

## Why 30

Measured with real selections, the old and the new way at the same time on
the same machine:

| Selection | One instance | Two groups | Saved |
|---|---|---|---|
| 18 tests (7 A, 11 B) | 149 s | 121 s | 28 s |
| 33 tests (15 A, 18 B) | 473 s | 307 s | 166 s |
| 403 tests (271 A, 132 B) | 94.8 min | 64.5 min | 30.3 min |

- The 403 tests are whole runs of `tests/run.sh` with the ML tests, second
  run of red tests included. The new way ran next to the old one all the
  time; the old one had the machine to itself for its last 30 min. Available
  RAM never below 10 GB.
- The selections in the run log, calculated with the test durations of a
  nightly run: with 14 to 17 tests 40 of 43 selections save less than a
  minute, from 30 tests on 97 of 100 save 3 minutes or more.
- A second instance needs memory and CPU next to the runs of other
  worktrees. For less than a minute it is not worth it.

## Consequences

- A large selection of one group only gains nothing and stays on one
  instance.
- The gain ends where the longer group ends: with 403 tests A took 64 min
  and B 35 min, because new tests land in A.
- Checked in `tests/check_rerun.sh` (both groups start, one second run for
  both, `UNIDAW_SERIAL=1`) and `test_map_flow` (`--groups`).
