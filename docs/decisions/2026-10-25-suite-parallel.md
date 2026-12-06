# Suite in parallel on two dawd instances

- **Status:** accepted
- **Date:** 2026-10-25

## Context

The suite ran on one dawd instance, all tests one after another: 15.5 min
with ML separation tests (182 tests, measured on 2026-10-25), 5.4 min of
that ML tests. Without ML tests (pre-commit without ML code) measured
11 min 18 s (179 tests, branch `suite-parallel`, port 8031). Most tests
create their own song tree and need nothing from earlier tests. Only the
first tests build on each other (seed in `treeSeed_fields`, then branch,
reset, delete …); together they take just under 1 min (53 s).

## Decision

- `tests/run.sh` starts the suite in two groups on two instances in
  parallel: group A on `DAWD_TEST_PORT`, group B on `DAWD_TEST_PORT` + 2
  (+ 1 is the session instance in session_restore_flow, + 20
  audio_api_flow).
- Group B is the list `GROUP_B` in `tests/run_tests.py`: only tests that
  run on their own. Checked: group B alone forwards and backwards green.
- Everything else is group A: the chain in its order, the ML separation
  tests (~10 GB RAM — never in both instances at once), the tests on the
  MIDI through loopback (recording and arm; the loopback is system-wide)
  and every new test that is not in `GROUP_B`.
- Balanced by measured duration: the long sound analyses (voice_*,
  timbre_punch_flow, reverb_echo_flow, drums_tempo_flow, find_repeats_flow)
  are in A.
- Output live with prefix `[A]`/`[B]`, at the end both summaries and
  all failures; exit ≠ 0 if a group is red. Ctrl-C/SIGTERM ends both runs
  with their instances (SIGTERM to run_tests.py, which ends its instance
  via the process group).
- One instance as before: `DAWD_TESTS=…` (subset, also the pre-push hook)
  or `DAWD_SERIAL=1` (emergency exit). The hooks stay unchanged.

## Consequences

- Measured (branch `suite-parallel`, no other suite at the start):

  | Run | serial | parallel |
  |---|---|---|
  | without ML (`DAWD_SKIP_ML=1`) | 11 min 18 s | 5 min 24 s |
  | with ML | ~15 min 30 s (main, 182 tests) | 10 min 34 s |

  Group A / B without ML 322 s / 295 s, with ML 633 s / 359 s.
  RAM peak (RSS of all test instances): without ML 2.8 GB, with ML 11.9 GB.
- With ML tests A is longer than B (the ML tests run in A on top).
  Optimized is the common case, the commit without ML code.
- Two hidden dependencies found (backwards run) and fixed: batch_flow
  read the whole event log of the instance (a step `batch` from
  recipe_flow was in it) — now only the log from the test start;
  recipe_flow also counted recipes of later tests in its search — now
  only its own.
- A new test lands in A. It only goes into `GROUP_B` after running alone;
  then check group B forwards and backwards.
- A suite takes the ports P to P + 3, P + 20 and P + 22
  (P = `DAWD_TEST_PORT`), plus UDP P + 1000 to P + 1003 (OSC).
  Addendum 2026-11-09: without `DAWD_TEST_PORT`, `tests/run.sh` picks P
  itself — the first free one of 7411, 7441, 7471 … — and locks it for the
  run (`flock`). Before, all suites took 7411; if two ran at the same time
  (worktree and pre-push hook), one used the instance of the other and
  ended it at the end with `quit` (2026-11-09).

Decision 2026-10-25: with ML tests group A is longer than B (633 s vs. 359 s) — that is good enough; the groups stay fixed.

Addendum 2026-12-05: the suite had grown to 259 tests and A had become
much longer than B (measured on 2026-12-04 with ML: A 21.7 min, B 8.1 min;
on 2026-12-05 without ML: A 19.4 min, B 7.7 min, whole run 19 min 23 s).
Thirteen long tests that run alone moved from A to B (sound analyses,
sound rebuilding, freeze, Surge names; list in `GROUP_B`). Each was checked
alone after `treeSeed_fields`, and group B ran backwards; that run found one
hidden dependency: `sound_level_guard_flow` left two 4OSC presets in the
config of the suite, which `match_tune_flow` counted as candidates. Now the
test deletes them after use. Measured after the move (same machine, no other
suite at the start):

| Run | A | B | whole run |
|---|---|---|---|
| without ML (`UNIDAW_SKIP_ML=1`) | 11.9 min | 14.1 min | 14 min 7 s |
| with ML | 16.1 min | 14.7 min | 16 min 6 s |

The long sound analyses no longer all run in A; the ML separation tests,
`voice_flow` and `voice_repeats_flow` stay in A.
