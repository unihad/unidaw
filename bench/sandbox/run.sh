#!/usr/bin/env bash
# Measurement prototype plugin sandboxing: builds shmbench (g++, one process) and
# runs the scenarios from README.md. Output: CSV on stdout. No audio device,
# no engine. Run time ~4 min (the blocks run at real-time pace).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
bin="${SHMBENCH_BIN:-$here/build/shmbench}"
mkdir -p "$(dirname "$bin")"
g++ -O2 -std=c++20 -pthread "$here/shmbench.cpp" -o "$bin"

echo "# $(date -Iseconds) $(uname -r) $(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2 | xargs) loadavg: $(cut -d' ' -f1-3 /proc/loadavg)"
echo "name,workers,parallel,frames,rate,paced,spinUs,workUs,fifo,blocks,medianUs,p99Us,p999Us,maxUs,blockMedianUs,blockP999Us,blockMaxUs,budgetUs,missed,crashDetectMs,blocksAfterCrash"

r() { "$bin" "$@"; }

# 512 frames at 44.1 kHz (dawd default: ALSA 512, budget 11.6 ms)
r --name inproc-512       --workers 0 --blocks 2000 --fifo 1
r --name sync-512         --workers 1 --blocks 2000 --fifo 1
r --name sync-512-spin50  --workers 1 --blocks 2000 --fifo 1 --spin-us 50
r --name sync-512-nofifo  --workers 1 --blocks 2000 --fifo 0
r --name sync-512-dsp2ms  --workers 1 --blocks 2000 --fifo 1 --work-us 2000
r --name chain8-512       --workers 8 --blocks 2000 --fifo 1
r --name par8-512         --workers 8 --blocks 2000 --fifo 1 --parallel 1

# 64 frames at 48 kHz (live over JACK, docs/live-audio.md; budget 1.33 ms)
r --name sync-64          --workers 1 --blocks 5000 --frames 64 --rate 48000 --fifo 1
r --name chain8-64        --workers 8 --blocks 5000 --frames 64 --rate 48000 --fifo 1
r --name chain8-64-spin50 --workers 8 --blocks 5000 --frames 64 --rate 48000 --fifo 1 --spin-us 50

# Offline render: blocks without pace, as fast as possible
r --name render-512       --workers 1 --blocks 20000 --paced 0 --fifo 0

# Crash: worker 0 of 4 dies after block 200 (SIGKILL), the rest keeps running
r --name crash-512        --workers 4 --blocks 500 --fifo 1 --kill-after 200
