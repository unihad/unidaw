#!/usr/bin/env bash
# Measure the load of N parallel development runs, like N agents working on
# unidaw at once: each run is a fresh worktree (tools/worktree_setup.sh,
# full build) followed by `bash tests/run.sh` with the tests you name in
# UNIDAW_TESTS — e.g. those of a typical change (tools/affected_tests.py).
#
#   UNIDAW_TESTS=<a,b> bash tools/measure_parallel.sh [<n>=2] [<ref>=HEAD]
#
# The worktrees are detached at <ref> under ~/.cache/unidaw-measure (not in
# /tmp: tmpfs would cost RAM) and removed at the end. tools/load_sample.py
# samples load, free RAM, swap and pressure (PSI) every 2 s; at the end the
# summary and the duration of each run. Logs and CSV stay (path in the output).
# Other work on the machine counts into the numbers — note what else ran.
set -e
n="${1:-2}"
ref="${2:-HEAD}"
if [ -z "$UNIDAW_TESTS" ]; then
    echo "measure_parallel: set UNIDAW_TESTS=<a,b>, the tests each run takes" >&2
    exit 2
fi
export UNIDAW_TESTS
repo="$(cd "$(dirname "$0")/.." && pwd)"
sha="$(git -C "$repo" rev-parse --verify "$ref^{commit}")"
base="$HOME/.cache/unidaw-measure"
mkdir -p "$base"
out="$(mktemp -d "$base/run-XXXXXX")"
echo "measure_parallel: $n runs at ${sha:0:9}, output $out"

python3 "$repo/tools/load_sample.py" "$out/load.csv" > "$out/summary.txt" &
sampler=$!

pids=()
for i in $(seq 1 "$n"); do
    wt="$out/wt$i"
    git -C "$repo" worktree add -q --detach "$wt" "$sha"
    # own process group per run (setsid), so the brake below can end it whole
    setsid bash -c '
        s=$SECONDS
        bash "$1/tools/worktree_setup.sh" "$1" > "$2/run$3.log" 2>&1
        b=$SECONDS
        rc=0
        bash "$1/tests/run.sh" >> "$2/run$3.log" 2>&1 || rc=$?
        echo "run$3: setup $(( (b - s) / 60 )) min $(( (b - s) % 60 )) s, total $(( (SECONDS - s) / 60 )) min $(( (SECONDS - s) % 60 )) s, exit $rc" > "$2/run$3.result"
    ' _ "$wt" "$out" "$i" &
    pids+=($!)
done
# Brake: below 1 GB of available RAM the machine is about to swap itself to a
# halt (seen with two parallel builds at -j16) — end all runs and say so.
while :; do
    alive=0
    for p in "${pids[@]}"; do kill -0 "$p" 2>/dev/null && alive=1; done
    [ "$alive" = 1 ] || break
    avail=$(awk '/^MemAvailable:/ { print $2 }' /proc/meminfo)
    if [ "$avail" -lt 1048576 ]; then
        echo "BRAKE: MemAvailable $((avail / 1024)) MB at ${SECONDS} s — all runs ended" | tee "$out/brake.txt"
        for p in "${pids[@]}"; do kill -TERM -- "-$p" 2>/dev/null || true; done
        sleep 5
        for p in "${pids[@]}"; do kill -KILL -- "-$p" 2>/dev/null || true; done
        break
    fi
    sleep 2
done
for p in "${pids[@]}"; do wait "$p" || true; done
kill -TERM "$sampler"
wait "$sampler" || true

cat "$out"/run*.result 2>/dev/null || true
cat "$out/summary.txt"
for i in $(seq 1 "$n"); do
    git -C "$repo" worktree remove --force "$out/wt$i"
done
echo "Logs: $out"
