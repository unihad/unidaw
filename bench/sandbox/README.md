# Measurement prototype for plugin sandboxing

Core question for `docs/plugin-sandboxing.md`: does the path of an audio
block to another process and back **within the same block** fit the
budget — that is, sandboxing without an extra block of latency?

`shmbench` starts N worker processes (fork). One slot per worker in shared
memory (mmap): control words, input and output (stereo, float). The host
writes the block, wakes the worker via futex, waits with a deadline (= the
budget of the block) for "done". The worker computes a gain plus optionally
a fixed load (`--work-us`) and reports its compute time. What is measured
is the **overhead**: round trip minus compute time in the worker. If a
worker misses the deadline, the host outputs silence (`missed`) and checks
whether the worker is still alive.

No audio device, no engine, no unidaw build. One `g++` process.

```
bash bench/sandbox/run.sh > bench/sandbox/results-<datum>-<rechner>.csv
```

## Scenarios (`run.sh`)

| Name | What |
| --- | --- |
| `inproc-512` | Comparison: the same "plugin" in its own process |
| `sync-512` | 1 worker, 512 frames at 44.1 kHz (budget 11.6 ms), in real-time pace, SCHED_FIFO |
| `sync-512-spin50` | plus 50 µs busy waiting before the futex |
| `sync-512-nofifo` | without real-time priority |
| `sync-512-dsp2ms` | worker computes 2 ms per block |
| `chain8-512` | 8 workers in a row in one host thread (chain of 8 plugins) |
| `par8-512` | 8 workers, one per host thread (graph with thread pool) |
| `sync-64`, `chain8-64`, `chain8-64-spin50` | 64 frames at 48 kHz (live over JACK, budget 1.33 ms) |
| `render-512` | without pace, as fast as possible (offline render) |
| `crash-512` | 4 workers, worker 0 dies after block 200 (SIGKILL) |

## Columns

- `medianUs`, `p99Us`, `p999Us`, `maxUs` — overhead per round trip (one plugin, one block).
- `blockMedianUs`, `blockP999Us`, `blockMaxUs` — sum per block and host thread
  (for `chain8` the whole chain).
- `missed` — deadline missed; `crashDetectMs` — time from the SIGKILL until the
  host detects the dead worker; `blocksAfterCrash` — blocks that kept running
  without it afterwards.

## Result 2026-10-25 (Ryzen 7 4800H, `results-2026-10-25-ryzen7-4800h.csv`)

Two other agents were building in parallel (loadavg 2–4); the values are
therefore rather pessimistic.

- One plugin, 512 frames: overhead median 55 µs, p99.9 0.10 ms, maximum
  0.11 ms — under 1 % of the budget. Without SCHED_FIFO up to 1 ms maximum
  (8 %).
- Chain of 8 plugins, 512 frames: sum median 0.43 ms, maximum 1.0 ms
  (9 % of the budget).
- 64 frames at 48 kHz: one plugin median 39 µs, max 0.10 ms (8 %); chain of
  8: sum median 0.13 ms, max 0.30 ms (22 % of the budget).
- Busy waiting (50 µs) did not help reliably (chain 64: worse).
- Crash: the host detects the dead worker after one deadline (11.7 ms = one
  block), the other three keep running (301 blocks without dropout).
- Without deadline no missed blocks. The first run had outliers of exactly
  one deadline — a bug in the prototype (futex waited on the value already
  set), fixed before this run.

Not measured: real plugins (Diva, Surge), passing MIDI, parameters and
playhead, load from many tracks, Wayland/X11 windows.

## With unidaw and real plugins

- `dawd_plugins.py` (phase 1): N × Dragonfly Room + N × Surge XT (VST3), in
  process vs. sandbox; raw data `results-2026-10-25-dawd-plugins.jsonl`.
- `dawd_plugins_phase4.py` (phase 4): VST3 and LV2 (Surge XT, Dexed, MDA
  JX10, x42-eq, Dragonfly Room), in process vs. grouping "per plugin" and
  "per module"; chain for the overhead per plugin and block, `addPlugin`
  for the host start; live only with `--live` (plays through the default
  device). Raw data `results-2026-10-26-phase4.jsonl`, table in
  `docs/plugin-sandboxing.md`, section 0.
