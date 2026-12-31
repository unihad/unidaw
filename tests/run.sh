#!/usr/bin/env bash
# unidaw: build and run the custom feature tests.
# Run before every commit — the tests catch regressions via the
# command API (what the Flow UI uses).
#
# UNIDAW_TESTS selects the tests:
#   (not set)  the choice of the push, for the working tree against
#              origin/main (uncommitted and untracked files too): the tests
#              that belong directly to the change and at most 30 random ones of
#              the others it affects, the same ones for the same state
#              (tools/hooks/push_tests.py,
#              docs/decisions/2026-12-29-runs-by-hand-choose-like-the-push.md);
#              after a merge of main without those that stay green
#              (tools/hooks/merge_tests.py)
#   a,b        these tests; guides_all_flow:<guide> walks only this guide
#              (docs/decisions/2026-12-27-new-plugin-selects-its-own-tests.md)
#   none       no test, only the checks and the build — also the result of
#              "not set" when no affected test is known
#   full       the full suite; only the nightly run sets it
#              (docs/decisions/2026-12-24-full-suite-only-at-night.md)
#
# The full suite and a large selection (tools/affected_tests.py --groups: from
# 30 tests on, docs/decisions/2026-12-24-large-selection-in-two-groups.md) run
# in two groups on two dawd instances in parallel (GROUP_B in
# tests/run_tests.py, docs/decisions/2026-10-25-suite-parallel.md): group A
# on UNIDAW_TEST_PORT (default: first free one of 7411, 7441 …), group B on UNIDAW_TEST_PORT + 2 (+ 1 is
# the session instance of group A). One instance with a smaller selection or
# with UNIDAW_SERIAL=1 (emergency exit).
#
# Red tests run once more, alone (with the tests they need before them) on one
# fresh instance. Green then = the run is green; the names go into the output
# and the run log (flakyTests). Red again = red. No second run when it is not
# known which tests are red (build error, a test instance died), and none with
# UNIDAW_RERUN=0 (tools/nightly.sh waits for a quiet machine before its own)
# (docs/decisions/2026-12-24-red-tests-run-once-more.md).
set -e
cd "$(dirname "$0")/.."
# Every run writes one JSON line to the run log at its end (also when red or
# aborted): time, reason, branch, selection, tests, duration, waiting times
# (locks, free memory), CPU time, smallest free RAM of the machine, result.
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
# One line "<heavy|midi|memory> <seconds>" per wait, from here and from
# tests/run_tests.py (logged_wait). heavy_from: set while this script waits, so
# that a run aborted during the wait still counts it.
export UNIDAW_SUITE_WAITS="$run_dir/waits"
heavy_from=""
heavy_waited () {
    [ -z "$heavy_from" ] || echo "heavy $((SECONDS - heavy_from))" >> "$UNIDAW_SUITE_WAITS"
    heavy_from=""
}
# Free RAM (MemAvailable) once a second until the end of the run: each new
# minimum is one line (kB), so an aborted run has its value too. Ends by itself
# if this script is killed; disown: the bare `wait` below must not wait for it.
# UNIDAW_MEMINFO: other file, only for checks.
meminfo="${UNIDAW_MEMINFO:-/proc/meminfo}"
python3 - "$run_dir/memory" "$meminfo" "$$" > /dev/null 2>&1 <<'EOF' &
import os, sys, time
out = os.open(sys.argv[1], os.O_WRONLY | os.O_CREAT | os.O_APPEND, 0o600)
low = None
while os.getppid() == int(sys.argv[3]):
    with open(sys.argv[2]) as f:
        free = next(int(l.split()[1]) for l in f if l.startswith("MemAvailable:"))
    if low is None or free < low:
        low = free
        os.write(out, b"%d\n" % free)
    time.sleep(1)
EOF
memory_pid=$!
disown "$memory_pid"
suite_started="$(date -Is)"
# suite_done=1 only right before a normal end. A SIGTERM before the trap stop
# below is set (build, heavy lock) kills bash, and the EXIT trap then sees
# $? = 0 — without the flag such a run would count as green.
suite_done=""
log_run () {
    local rc=$?
    # A signal to the whole process group can arrive a moment after the one
    # that ended this script (`timeout` sends both): from here on it must not
    # kill the processes that write the line. They inherit the ignored signals.
    trap '' INT TERM
    [ "$rc" = 0 ] && [ -z "$suite_done" ] && rc=143
    heavy_waited
    kill "$memory_pid" 2>/dev/null || true
    python3 - "$suite_log" "$UNIDAW_SUITE_RESULTS" "$UNIDAW_SUITE_WAITS" "$rc" "$SECONDS" "$suite_started" \
        "${UNIDAW_SUITE_REASON:-manual}" \
        "$(git symbolic-ref --short -q HEAD 2>/dev/null || git rev-parse --short HEAD 2>/dev/null || true)" \
        "${UNIDAW_TESTS:-none}" "${UNIDAW_SKIP_ML:-}" "${UNIDAW_SERIAL:-}" "$PWD" "$run_dir/memory" "$meminfo" <<'EOF' || true
import json, os, sys
log, results, waits, rc, secs, started, reason, branch, sel, skip_ml, serial, cwd, memory, meminfo = sys.argv[1:]
def read(path):   # one line "<ok> <total> [<red tests>]" per run_tests.py (one or two groups)
    ok = total = 0
    red = []
    try:
        for line in open(path):
            a, b, *names = line.split()
            ok += int(a)
            total += int(b)
            red += [n for n in ",".join(names).split(",") if n and n != "?"]
    except (OSError, ValueError):
        pass
    return total, total - ok, red
total, failed, red = read(results)
waited = {"heavy": 0.0, "midi": 0.0, "memory": 0.0}
try:
    for line in open(waits):
        kind, s = line.split()
        waited[kind] += float(s)
except (OSError, ValueError, KeyError):
    pass
# CPU time (user + system) of this run: the calling shell with every process
# below it that has ended and was waited for (build, tests, instances)
cpu = None
try:
    with open(f"/proc/{os.getppid()}/stat") as f:
        cpu = round(sum(map(int, f.read().rsplit(")", 1)[1].split()[11:15])) / os.sysconf("SC_CLK_TCK"), 1)
except (OSError, ValueError, IndexError):
    pass
# smallest free RAM in GB: the samples and one more now
free = []
try:
    with open(meminfo) as f:
        free += [int(l.split()[1]) for l in f if l.startswith("MemAvailable:")]
    with open(memory) as f:
        free += map(int, f)
except (OSError, ValueError, IndexError):
    pass
rc = int(rc)
# second run of the red tests: what is green there was only flaky; without a
# result of it (aborted, instance died) the first run stands
flaky = []
again, _, still = read(results + ".2")
if again and (rc == 0 or still):
    flaky = [n for n in red if n not in still]
    red, failed = still, len(still)
os.makedirs(os.path.dirname(log) or ".", exist_ok=True)
with open(log, "a") as f:
    f.write(json.dumps({
        "time": started, "reason": reason, "branch": branch, "dir": cwd,
        "selection": sel, "skipMl": skip_ml == "1", "serial": serial == "1",
        "tests": total, "failed": failed, "seconds": int(secs),
        "failedTests": red, "flakyTests": flaky,
        "waitHeavy": round(waited["heavy"], 1), "waitMidi": round(waited["midi"], 1),
        "waitMemory": round(waited["memory"], 1), "cpuSeconds": cpu,
        "minFreeGb": round(min(free) / 1024 / 1024, 2) if free else None,
        "result": "green" if rc == 0 else "aborted" if rc in (130, 143) else "red",
        "exit": rc}) + "\n")
EOF
    # The logs of a red or aborted run stay for reading; without run.pid
    # tests/clean_runs.py removes them after three days.
    if [ "$rc" != 0 ] && [ -n "$logs" ]; then
        rm -f "$run_dir/run.pid" "$UNIDAW_SUITE_RESULTS" "$UNIDAW_SUITE_RESULTS.2"
    else
        rm -rf "$run_dir"
    fi
}
logs=""
trap log_run EXIT
# From tools/hooks/merge_tests.py (set by the git hooks): the tests that are
# green for this state once the selected ones are
covers="${UNIDAW_TESTS_COVER:-}"
unset UNIDAW_TESTS_COVER
if [ -z "$UNIDAW_TESTS" ]; then
    if git rev-parse -q --verify refs/remotes/origin/main > /dev/null 2>&1; then
        UNIDAW_TESTS="$(python3 tools/hooks/push_tests.py origin/main)" || UNIDAW_TESTS=""
        { read -r UNIDAW_TESTS; read -r covers; } < <(python3 tools/hooks/merge_tests.py origin/main "$UNIDAW_TESTS")
    fi
    export UNIDAW_TESTS="${UNIDAW_TESTS:-none}"
    echo "Direct and random tests of the change against origin/main: $UNIDAW_TESTS"
fi
# A green run notes the state of the working tree and its tests
# (tools/suite_stamp.sh); the hooks then do not run them again for the same
# state (docs/decisions/2026-12-24-green-selection-counts-for-the-same-state.md).
# Not with a switch that leaves out a part of the selected tests.
tree=""
if [ "$UNIDAW_SERIAL" != 1 ] && [ "$UNIDAW_SKIP_ML" != 1 ] && [ -z "$UNIDAW_GUIDES" ]; then
    tree="$(bash tools/suite_stamp.sh tree 2>/dev/null)" || tree=""
fi
note_green () {   # only if nothing changed during the run
    if [ -n "$tree" ] && [ "$(bash tools/suite_stamp.sh tree 2>/dev/null)" = "$tree" ] &&
       bash tools/suite_stamp.sh mark "$tree" "$UNIDAW_TESTS${covers:+,$covers}"; then
        echo "Noted as green for this state (tree $tree): commit and push do not run these tests again"
    fi
}
# Browser checks (headless Chromium): playwright from tests/node_modules. A
# full run and UNIDAW_TESTS=…,ui need it — without it they would skip every
# check of the Flow UI and still be green (tests/check_browser.sh).
export NODE_PATH="$PWD/tests/node_modules${NODE_PATH:+:$NODE_PATH}"
case ",$UNIDAW_TESTS," in
    ,full,|*,ui,*) bash tests/check_browser.sh ;;
esac
python3 tests/check_literals.py
bash tests/check_patches.sh
bash tests/check_run_abort.sh
bash tests/check_hooks.sh
bash tests/check_rerun.sh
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
    heavy_from=$SECONDS
    flock 8
    heavy_waited
fi
jobs="${UNIDAW_BUILD_JOBS:-$(awk -v n="$(nproc)" '/^MemAvailable:/ { j = int(($2 - 4194304) / 2097152); print (j < 2 ? 2 : (j > n ? n : j)) }' /proc/meminfo)}"
nice -n 10 cmake --build dawd/build -j"$jobs"
exec 8>&-
if [ "$UNIDAW_TESTS" = none ]; then
    echo "Build ok, no tests run (no affected test known; the nightly run has the full suite)"
    note_green
    suite_done=1
    exit 0
fi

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

# The test runs go to the background (not exec), so that the run log gets its
# line at the end; SIGTERM/SIGINT go on to them via stop.
rc=0
groups=1
if [ "$UNIDAW_SERIAL" = 1 ]; then :
elif [ "$UNIDAW_TESTS" = full ]; then groups=2
elif [ "$(python3 tools/affected_tests.py --groups "$UNIDAW_TESTS")" = 2 ]; then groups=2
fi
if [ "$groups" = 1 ]; then   # one instance
    python3 tests/run_tests.py &
    pids=($!)
    wait "${pids[0]}" || rc=$?
else
    logs="$run_dir"
    start=$SECONDS
    for g in A B; do
        p=$port; [ "$g" = B ] && p=$((port + 2))
        UNIDAW_GROUP=$g UNIDAW_TEST_PORT=$p python3 tests/run_tests.py > "$logs/$g.log" 2>&1 &
        pids+=($!)
        # output live with prefix; tail ends with the test run
        tail --pid="$!" -n +1 -f "$logs/$g.log" | sed -u "s/^/[$g] /" &
    done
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
    fi
fi

# The red tests once more. Their names are only known if every group wrote its
# result line and none of them says "?" (tests/run_tests.py).
red=""
if [ "$rc" != 0 ] && [ "${UNIDAW_RERUN:-1}" != 0 ]; then
    red="$(awk -v groups="$groups" '
        $3 == "?" || ($1 < $2 && $3 == "") { unknown = 1 }
        $3 != "" { red = red (red == "" ? "" : ",") $3 }
        END { if (NR == groups && !unknown) print red }' "$UNIDAW_SUITE_RESULTS" 2>/dev/null)" || red=""
fi
if [ -n "$red" ] && again="$(python3 tools/affected_tests.py --tests "$red")"; then
    echo
    echo "Red tests once more, only the second result counts: $red"
    UNIDAW_SUITE_RESULTS="$UNIDAW_SUITE_RESULTS.2" UNIDAW_TESTS="$again" python3 tests/run_tests.py &
    pids=($!)
    rc=0
    wait "${pids[0]}" || rc=$?
    echo
    if [ "$rc" = 0 ]; then
        # the summary of the whole run, as if it had been green at once
        total="$(awk '{ n += $2 } END { print n }' "$UNIDAW_SUITE_RESULTS")"
        echo "$total/$total tests ok"
        echo "Flaky, red at first and green in the second run: $red"
    else
        echo "Still red in the second run (first run: $red)"
    fi
fi

if [ "$rc" = 0 ]; then note_green; fi
suite_done=1
exit "$rc"
