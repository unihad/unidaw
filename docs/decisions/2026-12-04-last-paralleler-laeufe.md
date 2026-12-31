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

## Addendum 2026-12-27: one budget for compute runs

(accepted with the approval of the PR)

Fits and checks of DSP models run for hours in process pools, several agents
at once, each script with a pool of its own (4 to 14 workers). On one day 91
Python processes held about 31 GB; the kernel killed programs that had
nothing to do with them. 11 GB more lay in temp folders in `/tmp`, which is
RAM.

- All compute runs together get **10 GB and 16 processes**, one run 5 GB and
  8 processes unless it asks for another share (`tools/compute_run.py`). A
  run waits until its share is free and 2 GB of RAM stay free next to it.
- The limit is technical, not only a rule: each run lives in a systemd scope
  with `MemoryMax`. A run over its share ends alone.
- `measure_effect` and `fit_effect` put the first process pool of any script
  that imports them under the budget. Scripts that import neither start
  through `tools/compute_run.py` — that part is a rule.
- Temp folders of compute runs lie on the disk
  (`~/.cache/unidaw-compute/tmp`) and go with their process.
- Not chosen: the lock for builds and ML tests. A fit takes hours, builds
  would wait for it.
- Consequence: with more than two runs at once the third one waits, a queue
  of long fits takes longer.

## Addendum 2026-12-28: no script named like a module of Python

(accepted with the approval of the PR)

The memory of the machine ran out twice, although the compute runs kept to
their budget. One script in a run folder was called `glob.py` and started
four worker processes. An `import glob` in that folder loaded the script
instead of Python's module. Each worker failed at an import, and the hook of
Ubuntu for uncaught errors imports `glob` too: every worker started four
more. The kernel log lists over 1300 `python3` processes of about 8 MB at once,
the session they came from reached 28 and 29 GB.

- `tools/compute_run.py` ends a script when a file or package in front of
  Python's own modules on the path has the name of one. It checks before its
  own imports; `measure_effect` loads it first. It ends with `SystemExit`,
  not with an error, so that hook does not run.
- Limit: a script that loads none of these tools is not checked and not under
  the budget, as on that day. Against that only a limit around the whole
  session of an agent helps; it does not belong to this repo.

## Addendum 2026-12-28: a start hook for the scripts in the run folders

(accepted with the approval of the PR)

Many scripts with a process pool in the run folders import neither
`measure_effect` nor `fit_effect`, so the budget did not hold them. A limit
per session of an agent keeps one session small, but does not make the runs of
several sessions wait for each other.

- `tools/compute_hook.py` installs a small file that Python loads at every
  start. For a script in the run folders it calls
  `compute_run.guard()`: the first pool takes the default share or waits.
- **Elsewhere nothing changes.** The hook compares two paths and stops. If it
  fails or the repo is gone, the script runs on without a limit; only in a run
  folder one line on stderr says so.
- Virtual environments have no user site folder, and many of these scripts run
  in one. All of them were made from a Python that uv installed, so the hook
  also goes into the library folder of those.
- The hook does not refuse a script folder with a file named like a module of
  Python: it must not end a script that asked for none of our tools. Workers
  that start themselves again then stay in the scope of the run, with its
  memory and its 256 threads.
- Installed by hand from the main checkout, not by a build or a git hook: it
  changes files outside the repo.
- Not covered: `python -I`, `-s` and `-S`, virtual environments of the system's
  `python3`, a Python that uv installs later (install again), processes
  started without a pool. For those `tools/compute_run.py` in front stays the
  rule.
- Consequence: a script in a run folder that needs more than 5 GB must start
  through `tools/compute_run.py --gb N`, else the kernel ends it; a pool gets
  at most 8 workers.
