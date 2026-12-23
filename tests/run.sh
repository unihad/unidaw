#!/usr/bin/env bash
# unidaw: build and run the custom feature tests.
# Run before every commit — the suite catches regressions via the
# command API (what the Flow UI uses).
#
# The suite runs in two groups on two dawd instances in parallel (GROUP_B in
# tests/run_tests.py, docs/decisions/2026-10-25-suite-parallel.md): group A
# on UNIDAW_TEST_PORT (default: first free one of 7411, 7441 …), group B on UNIDAW_TEST_PORT + 2 (+ 1 is
# the session instance of group A). One instance as before with
# UNIDAW_TESTS=a,b (subset) or UNIDAW_SERIAL=1 (emergency exit).
set -e
cd "$(dirname "$0")/.."
# Every run writes one JSON line to the run log at its end (also when red or
# aborted): time, reason, branch, selection, tests, duration, result.
# UNIDAW_SUITE_REASON is set by the git hooks (pre-commit, pre-push) and the
# nightly run; else "manual". UNIDAW_SUITE_LOG: other file (checks with stubs).
# Summary: python3 tools/suite_runs.py.
suite_log="${UNIDAW_SUITE_LOG:-${XDG_STATE_HOME:-$HOME/.local/state}/unidaw/suite-runs.jsonl}"
# Folder of this run (logs of the groups, results), next to the run folders of
# tests/run_tests.py in TMPDIR. run.pid: a run ended by SIGKILL leaves both,
# the next run removes them (tests/clean_runs.py). Runs on the home disk use
# TMPDIR=~/.cache/unidaw-tests (AGENTS.md, Tests).
mkdir -p "${TMPDIR:-/tmp}"
python3 tests/clean_runs.py
run_dir="$(mktemp -d "${TMPDIR:-/tmp}/dawd-suite-XXXXXX")"
echo $$ > "$run_dir/run.pid"
export UNIDAW_SUITE_RESULTS="$run_dir/results"
suite_started="$(date -Is)"
# suite_done=1 only right before a normal end. A SIGTERM before the trap stop
# below is set (build, heavy lock) kills bash, and the EXIT trap then sees
# $? = 0 — without the flag such a run would count as green.
suite_done=""
log_run () {
    local rc=$?
    [ "$rc" = 0 ] && [ -z "$suite_done" ] && rc=143
    python3 - "$suite_log" "$UNIDAW_SUITE_RESULTS" "$rc" "$SECONDS" "$suite_started" \
        "${UNIDAW_SUITE_REASON:-manual}" \
        "$(git symbolic-ref --short -q HEAD 2>/dev/null || git rev-parse --short HEAD 2>/dev/null || true)" \
        "${UNIDAW_TESTS:-full}" "${UNIDAW_SKIP_ML:-}" "${UNIDAW_SERIAL:-}" "$PWD" <<'EOF' || true
import json, os, sys
log, results, rc, secs, started, reason, branch, sel, skip_ml, serial, cwd = sys.argv[1:]
ok = total = 0
try:   # one line "<ok> <total>" per run_tests.py (one or two groups)
    for line in open(results):
        a, b = line.split()
        ok += int(a)
        total += int(b)
except (OSError, ValueError):
    pass
rc = int(rc)
os.makedirs(os.path.dirname(log) or ".", exist_ok=True)
with open(log, "a") as f:
    f.write(json.dumps({
        "time": started, "reason": reason, "branch": branch, "dir": cwd,
        "selection": sel, "skipMl": skip_ml == "1", "serial": serial == "1",
        "tests": total, "failed": total - ok, "seconds": int(secs),
        "result": "green" if rc == 0 else "aborted" if rc in (130, 143) else "red",
        "exit": rc}) + "\n")
EOF
    # The logs of a red or aborted run stay for reading; without run.pid
    # tests/clean_runs.py removes them after three days.
    if [ "$rc" != 0 ] && [ -n "$logs" ]; then
        rm -f "$run_dir/run.pid" "$UNIDAW_SUITE_RESULTS"
    else
        rm -rf "$run_dir"
    fi
}
logs=""
trap log_run EXIT
# A green full run (all tests, ML included) stamps the state of the working
# tree (tools/suite_stamp.sh); the hooks then skip a second full run for the
# same state (docs/decisions/2026-12-05-targeted-tests-on-commit-full-suite-before-push.md).
tree=""
if [ -z "$UNIDAW_TESTS" ] && [ "$UNIDAW_SERIAL" != 1 ] && [ "$UNIDAW_SKIP_ML" != 1 ]; then
    tree="$(bash tools/suite_stamp.sh tree 2>/dev/null)" || tree=""
fi
# Browser checks (headless Chromium): playwright from tests/node_modules. A
# full run and UNIDAW_TESTS=…,ui need it — without it they would skip every
# check of the Flow UI and still be green (tests/check_browser.sh).
export NODE_PATH="$PWD/tests/node_modules${NODE_PATH:+:$NODE_PATH}"
case ",$UNIDAW_TESTS," in
    ,,|*,ui,*) bash tests/check_browser.sh ;;
esac
python3 tests/check_literals.py
bash tests/check_patches.sh
bash tests/check_run_abort.sh
bash tests/check_hooks.sh
bash dawd/patches/apply.sh
# Machine-wide at most one heavy job at a time — a build or an ML test (all
# worktrees, hooks; tests/run_tests.py takes the same lock per ML test): two
# builds with -j$(nproc) each, or a build next to an ML test, push the machine
# into swap. The second one waits; with nice the desktop stays usable
# (docs/decisions/2026-12-04-last-paralleler-laeufe.md).
# Compile jobs: UNIDAW_BUILD_JOBS, default one per 2 GB of available RAM
# minus 4 GB for other suites (a compiler of an engine unity file takes up to
# ~2.4 GB, of an own source ~1.3 GB), at least 2, at most all cores.
# UNIDAW_HEAVY_LOCK: other lock file, only for checks that run a copy of
# this script with stubs (they must not wait for a real build).
heavy_lock="${UNIDAW_HEAVY_LOCK:-/tmp/unidaw-heavy.lock}"
exec 8>"$heavy_lock"
if ! flock -n 8; then
    echo "waiting for another unidaw build or ML test ($heavy_lock)"
    flock 8
fi
jobs="${UNIDAW_BUILD_JOBS:-$(awk -v n="$(nproc)" '/^MemAvailable:/ { j = int(($2 - 4194304) / 2097152); print (j < 2 ? 2 : (j > n ? n : j)) }' /proc/meminfo)}"
nice -n 10 cmake --build dawd/build -j"$jobs"
exec 8>&-

# Base port P: the first of 7411, 7441, 7471 … whose ports are free
# (tests/ports_free.py) and which no other suite has locked. The run with
# its children holds the lock (flock on fd 9) until the end — so two suites
# at the same time (worktrees, pre-push hook) never share an instance.
# UNIDAW_TEST_PORT sets P; if it is taken, the run aborts.
# The lock files are machine-wide in /tmp, never under TMPDIR: a run with
# its own TMPDIR (temp files on the home disk) must still see the locks of
# the other suites. UNIDAW_PORT_LOCK_DIR: other folder, only for checks that
# run a copy of this script with stubs.
port_lock_dir="${UNIDAW_PORT_LOCK_DIR:-/tmp}"
port=""
for p in ${UNIDAW_TEST_PORT:-$(seq 7411 30 7981)}; do
    exec 9>"$port_lock_dir/dawd-test-port-$p.lock"
    if flock -n 9 && python3 tests/ports_free.py "$p"; then port=$p; break; fi
    exec 9>&-
done
if [ -z "$port" ]; then
    echo "kein freier Test-Port${UNIDAW_TEST_PORT:+ (UNIDAW_TEST_PORT=$UNIDAW_TEST_PORT ist belegt)}" >&2
    exit 1
fi
[ "$port" != "${UNIDAW_TEST_PORT:-7411}" ] && echo "Test-Port $port (7411 belegt)"
export UNIDAW_TEST_PORT=$port

pids=()
stop () {   # end the test runs: SIGTERM -> run_tests.py cleans up its instance
    trap - INT TERM
    for p in "${pids[@]}"; do kill -TERM "$p" 2>/dev/null || true; done
    # Wait only for the test runs: a bare `wait` loops forever ("pid … is
    # not a child of this shell") when SIGTERM hit the whole process group
    # and killed the tail/sed pipelines too. tail ends with its test run.
    wait "${pids[@]}" 2>/dev/null || true
    echo "Suite abgebrochen${logs:+ (Logs: $logs)}"
    exit 130
}
trap stop INT TERM

# One instance: in the background (not exec), so that the run log gets its
# line at the end; SIGTERM/SIGINT go on to the test run via stop.
if [ -n "$UNIDAW_TESTS" ] || [ "$UNIDAW_SERIAL" = 1 ]; then
    python3 tests/run_tests.py &
    pids+=($!)
    rc=0
    wait "${pids[0]}" || rc=$?
    suite_done=1
    exit "$rc"
fi

logs="$run_dir"

start=$SECONDS
for g in A B; do
    p=$port; [ "$g" = B ] && p=$((port + 2))
    UNIDAW_GROUP=$g UNIDAW_TEST_PORT=$p python3 tests/run_tests.py > "$logs/$g.log" 2>&1 &
    pids+=($!)
    # output live with prefix; tail ends with the test run
    tail --pid="$!" -n +1 -f "$logs/$g.log" | sed -u "s/^/[$g] /" &
done
rc=0
wait "${pids[0]}" || rc=1
wait "${pids[1]}" || rc=1
wait   # tail/sed

echo
echo "Suite parallel: $(( (SECONDS - start) / 60 )) min $(( (SECONDS - start) % 60 )) s"
for g in A B; do
    echo "Gruppe $g: $(grep -E '^[0-9]+/[0-9]+ tests ok$' "$logs/$g.log" || echo 'keine Zusammenfassung')"
done
if [ "$rc" != 0 ]; then
    echo
    echo "Failures:"
    for g in A B; do
        sed -n '/^Failures:$/,$p' "$logs/$g.log" | grep '^  - ' | sed "s/^  - /  - [$g] /" || true
    done
    # without a summary (crash): the end of the log
    for g in A B; do
        grep -qE '^[0-9]+/[0-9]+ tests ok$' "$logs/$g.log" || { echo "[$g] Ende des Logs:"; tail -5 "$logs/$g.log"; }
    done
    echo "Logs: $logs"
    exit 1
fi
# stamp only if nothing changed during the run
if [ -n "$tree" ] && [ "$(bash tools/suite_stamp.sh tree 2>/dev/null)" = "$tree" ]; then
    bash tools/suite_stamp.sh mark "$tree"
    echo "Full suite green for this state (tree $tree)"
fi
suite_done=1
