# Parallel development runs share the machine: one build and one ML test at a time

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-04

## Context

Several agents work on unidaw at the same time, each in its own worktree.
Each one builds the engine from scratch (`tools/worktree_setup.sh`, then
`tests/run.sh`) and runs the suite (two instances, groups A/B,
[decision](2026-10-25-suite-parallel.md)); the pre-push hook runs the ML
tests ([decision](2026-10-25-ml-tests-vor-dem-push.md)).

Measured on a machine with 16 cores and 30 GB RAM
(`tools/measure_parallel.sh 2`: two fresh worktrees, setup + whole suite
at the same time):

- **Before:** `cmake --build -j$(nproc)` in both runs = 32 compilers of up
  to ~2.4 GB each. 75 s after the compilers started, available RAM fell
  from 20 GB to 0.2 GB, swap was full (8 of 8 GB), memory pressure (PSI
  memory full avg10) 76 %, load 74. The desktop froze and the run had to
  be aborted after less than 3 minutes.
- **After:** see "Measured after" below.

## Decision

- Machine-wide **at most one heavy job at a time: a build or an ML test**
  (flock on `/tmp/unidaw-heavy.lock`, all worktrees and hooks).
  `tests/run.sh` holds it during `cmake --build`, `tests/run_tests.py`
  during each test in `ML_TESTS` (~10 GB RAM each). The second one waits
  ("waiting for another unidaw build or ML test"); the other tests of a
  suite keep running.
- Compile jobs: `UNIDAW_BUILD_JOBS`, default one per 2 GB of available RAM
  at the start of the build minus 4 GB for other suites, at least 2, at
  most all cores. Measured peak per compiler: up to 2.4 GB for an engine
  unity file (`tracktion_engine_playback.cpp`, `…_model_1.cpp`), ~1.3 GB
  for an own source file. The build runs with `nice -n 10`, so the
  desktop stays usable.
- Suites themselves still run in parallel (no lock for the whole suite):
  without builds and ML tests they share the machine well.
- Measuring: `tools/measure_parallel.sh [<n>] [<ref>]` (with
  `tools/load_sample.py`) repeats the measurement; it ends all runs as
  soon as available RAM falls below 1 GB.
- Yardstick for "the machine is not overloaded": no OOM kill, available
  RAM never below 2 GB, swap does not grow by more than 1 GB, PSI memory
  full (avg10) below 10 %.

## Measured after

`tools/measure_parallel.sh 2`, same machine, other agents' work running
next to it as usual:

- Both runs green, 36 min each (setup 1.5 min, the builds one after the
  other, suite 22 min; the ML tests of the two suites one after the
  other).
- Without outside load (the whole suite phase, 27 min): available RAM
  never below 7.2 GB, swap unchanged, PSI memory 0 %, load up to 22
  (CPU only). The build phase alone: available RAM never below 4.5 GB,
  PSI memory full at most 1 %.
- For 5 minutes a third build ran outside the lock (a checkout with the
  older `tests/run.sh`, `-j16`) next to the locked build: available RAM
  1.2 GB, swap 4.5 → 8 GB, PSI memory full up to 8.5 %, no OOM kill. That
  is the case the lock prevents as soon as every checkout has it.

## Consequences

- Two agents that build at the same time take longer: the second one
  waits for the first build.
- The locks live in `/tmp` and are released by the kernel when a run
  ends or crashes — no stale lock.
- The hooks need no change: they call `tests/run.sh`.

## Addendum 2026-12-05: MIDI loopback

All suite instances on the machine use the same ALSA Midi-Through loopback
(client 14:0). With several suites at once, one instance hears the data of
the other: a MIDI recording got 0 notes, `midi_sync_flow` saw MIDI clock
and MTC of another suite while its own sync was off.

- The tests that send to or read from 14:0 (`MIDI_TESTS` in
  `tests/run_tests.py`) run machine-wide one at a time: `run_tests.py`
  holds `/tmp/unidaw-midi.lock` (`UNIDAW_MIDI_LOCK`) during each of them
  ("waiting for another unidaw suite on the MIDI loopback"). The other
  tests of a suite keep running.
- Not chosen: an own virtual MIDI port per suite. The daemon in
  `--interface-sim` opens only the Midi Through loopback; another port
  would need a change in the daemon only for tests. The lock costs a few
  seconds of waiting, the MIDI tests together take under a minute.
- An instance outside the suite (a developer instance with MIDI sync on)
  still sends to 14:0; the lock does not cover it.

## Addendum 2026-12-22: free memory before the 53-class model

(accepted with the approval of the PR)

With the 53-class model installed, unidaw takes 10-11 GB in `classes_flow`.
The lock does not see browsers and other suites: on one day the kernel
killed the instance three times, and systemd ended the service or terminal
the suite ran in along with it.

- Before it takes the lock, `classes_flow` waits up to 5 min
  (`UNIDAW_MEGA53_WAIT`, seconds) for 14 GB (`UNIDAW_MEGA53_GB`) of
  available RAM.
- Still less when the job would start: the test checks only the error texts
  and prints "skip compareClasses (only … GB of memory free …)". The nightly
  run on the quiet machine is the one that has to run it.
- A run that has to prove the model greps for that skip line.
