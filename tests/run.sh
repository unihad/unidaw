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
# A green full run (all tests, ML included) stamps the state of the working
# tree (tools/suite_stamp.sh); the hooks then skip a second full run for the
# same state (docs/decisions/2026-12-05-targeted-tests-on-commit-full-suite-before-push.md).
tree=""
if [ -z "$UNIDAW_TESTS" ] && [ "$UNIDAW_SERIAL" != 1 ] && [ "$UNIDAW_SKIP_ML" != 1 ]; then
    tree="$(bash tools/suite_stamp.sh tree 2>/dev/null)" || tree=""
fi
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
port=""
for p in ${UNIDAW_TEST_PORT:-$(seq 7411 30 7981)}; do
    exec 9>"${TMPDIR:-/tmp}/dawd-test-port-$p.lock"
    if flock -n 9 && python3 tests/ports_free.py "$p"; then port=$p; break; fi
    exec 9>&-
done
if [ -z "$port" ]; then
    echo "kein freier Test-Port${UNIDAW_TEST_PORT:+ (UNIDAW_TEST_PORT=$UNIDAW_TEST_PORT ist belegt)}" >&2
    exit 1
fi
[ "$port" != "${UNIDAW_TEST_PORT:-7411}" ] && echo "Test-Port $port (7411 belegt)"
export UNIDAW_TEST_PORT=$port

if [ -n "$UNIDAW_TESTS" ] || [ "$UNIDAW_SERIAL" = 1 ]; then
    exec python3 tests/run_tests.py
fi

logs="$(mktemp -d "${TMPDIR:-/tmp}/dawd-suite-XXXXXX")"
pids=()
stop () {   # end both groups: SIGTERM -> run_tests.py cleans up its instance
    trap - INT TERM
    for p in "${pids[@]}"; do kill -TERM "$p" 2>/dev/null || true; done
    # Wait only for the two test runs: a bare `wait` loops forever ("pid … is
    # not a child of this shell") when SIGTERM hit the whole process group
    # and killed the tail/sed pipelines too. tail ends with its test run.
    wait "${pids[@]}" 2>/dev/null || true
    echo "Suite abgebrochen (Logs: $logs)"
    exit 130
}
trap stop INT TERM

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
rm -rf "$logs"
# stamp only if nothing changed during the run
if [ -n "$tree" ] && [ "$(bash tools/suite_stamp.sh tree 2>/dev/null)" = "$tree" ]; then
    bash tools/suite_stamp.sh mark "$tree"
    echo "Full suite green for this state (tree $tree)"
fi
