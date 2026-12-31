#!/usr/bin/env bash
# Checks that SIGTERM ends tests/run.sh cleanly: a copy of run.sh runs in a
# temp folder with stubs (no build, run_tests.py loops until SIGTERM), once
# SIGTERM goes to the run.sh process alone, once to its whole process group.
# Expected each time: both groups got SIGTERM, exit 130, exactly one line
# "Suite abgebrochen", no "not a child of this shell" loop, nothing of the
# group left, one line "aborted" in the run log. The same for a run of some
# tests (UNIDAW_TESTS, one instance), SIGTERM to run.sh alone. The copy takes its own heavy lock (UNIDAW_HEAVY_LOCK), so it
# never waits for a real build or ML test elsewhere on the machine.
# Then SIGKILL: a killed run leaves its folders, the next run (other TMPDIR)
# removes them and keeps those of a running one (tests/clean_runs.py).
# Runs in tests/run.sh; exit 1 on errors.
set -e
here="$(cd "$(dirname "$0")/.." && pwd)"
tmp="$(mktemp -d "${TMPDIR:-/tmp}/dawd-run-abort-XXXXXX")"
trap 'rm -rf "$tmp"' EXIT

mkdir -p "$tmp/tests" "$tmp/dawd/patches" "$tmp/bin"
cp "$here/tests/run.sh" "$here/tests/clean_runs.py" "$tmp/tests/"
# clean_runs.py looks into ~/.cache too: a home of its own
export HOME="$tmp/home"
mkdir -p "$HOME"
for f in tests/check_patches.sh tests/check_run_abort.sh tests/check_hooks.sh tests/check_browser.sh dawd/patches/apply.sh; do
    echo 'exit 0' > "$tmp/$f"
done
echo 'exit 0' > "$tmp/tests/check_rerun.sh"
printf 'import sys\nsys.exit(0)\n' > "$tmp/tests/check_literals.py"
cp "$tmp/tests/check_literals.py" "$tmp/tests/ports_free.py"
# cmake stub: with ABORT_IN_BUILD it marks the start and hangs like a long build
printf '#!/bin/sh\n[ -n "$ABORT_IN_BUILD" ] || exit 0\ntouch started-build\nexec sleep 30\n' > "$tmp/bin/cmake"
chmod +x "$tmp/bin/cmake"
cat > "$tmp/tests/run_tests.py" <<'EOF'
import os, signal, sys, tempfile, time
g = os.environ.get("UNIDAW_GROUP") or "S"
if os.environ.get("STUB_QUICK"):
    sys.exit(0)
if os.environ.get("STUB_FOLDERS"):   # like the real one: run folder with run.pid, a browser profile in it
    d = tempfile.mkdtemp(prefix="dawd-test-run-")
    open(os.path.join(d, "run.pid"), "w").write(str(os.getpid()))
    os.makedirs(os.path.join(d, "t", "playwright-artifacts-x"))
def term(*_):
    open(f"term-{g}", "w").close()
    sys.exit(1)
signal.signal(signal.SIGTERM, term)
open(f"started-{g}", "w").close()
while True:
    print("x", flush=True)
    time.sleep(0.2)
EOF

fails=0
fail () { echo "  FAIL $mode: $1"; fails=$((fails + 1)); }

set -m   # every background job gets its own process group (pgid = pid)
for mode in pid group subset; do
    rm -f "$tmp"/started-* "$tmp"/term-* "$tmp/runs.jsonl"
    groups="A B"; tests=full
    [ "$mode" = subset ] && groups=S && tests=x
    (cd "$tmp" && unset UNIDAW_TESTS UNIDAW_SERIAL UNIDAW_TEST_PORT &&
        TMPDIR="$tmp" PATH="$tmp/bin:$PATH" UNIDAW_HEAVY_LOCK="$tmp/heavy.lock" UNIDAW_PORT_LOCK_DIR="$tmp" \
        UNIDAW_SUITE_LOG="$tmp/runs.jsonl" UNIDAW_TESTS="$tests" \
        exec bash tests/run.sh) > "$tmp/out-$mode" 2>&1 &
    sp=$!
    started () { for g in $groups; do [ -e "$tmp/started-$g" ] || return 1; done; }
    for _ in $(seq 100); do
        started && break
        sleep 0.1
    done
    started || fail "groups did not start"
    sleep 0.5
    if [ "$mode" != group ]; then kill -TERM "$sp"; else kill -TERM -- "-$sp"; fi
    for _ in $(seq 100); do kill -0 "$sp" 2>/dev/null || break; sleep 0.1; done
    if kill -0 "$sp" 2>/dev/null; then
        fail "run.sh still running 10 s after SIGTERM"
        kill -KILL -- "-$sp" 2>/dev/null || true
    fi
    rc=0; wait "$sp" || rc=$?
    [ "$rc" = 130 ] || fail "exit $rc instead of 130"
    n=$(tr -d '\0' < "$tmp/out-$mode" | grep -c '^Suite abgebrochen' || true)
    [ "$n" = 1 ] || fail "$n lines \"Suite abgebrochen\" instead of 1"
    tr -d '\0' < "$tmp/out-$mode" | grep -q 'not a child' && fail "wait loop (not a child of this shell)"
    for g in $groups; do [ -e "$tmp/term-$g" ] || fail "group $g got no SIGTERM"; done
    grep -c '"result": "aborted"' "$tmp/runs.jsonl" 2>/dev/null | grep -qx 1 || fail "no line \"aborted\" in the run log"
    for _ in $(seq 30); do kill -0 -- "-$sp" 2>/dev/null || break; sleep 0.1; done
    if kill -0 -- "-$sp" 2>/dev/null; then
        fail "processes of the run left after 3 s"
        kill -KILL -- "-$sp" 2>/dev/null || true
    fi
    [ "$fails" = 0 ] || { echo "  output ($mode):"; tr -d '\0' < "$tmp/out-$mode" | grep -v '^\[' | head -5; }
done

# SIGTERM to the process group during the build (before trap stop)
mode=build
rm -f "$tmp"/started-* "$tmp/runs.jsonl"
(cd "$tmp" && unset UNIDAW_TESTS UNIDAW_SERIAL UNIDAW_TEST_PORT &&
    TMPDIR="$tmp" PATH="$tmp/bin:$PATH" UNIDAW_HEAVY_LOCK="$tmp/heavy.lock" UNIDAW_PORT_LOCK_DIR="$tmp" \
    UNIDAW_SUITE_LOG="$tmp/runs.jsonl" UNIDAW_TESTS=x ABORT_IN_BUILD=1 \
    exec bash tests/run.sh) > "$tmp/out-$mode" 2>&1 &
sp=$!
for _ in $(seq 100); do [ -e "$tmp/started-build" ] && break; sleep 0.1; done
[ -e "$tmp/started-build" ] || fail "build did not start"
kill -TERM -- "-$sp"
for _ in $(seq 100); do kill -0 "$sp" 2>/dev/null || break; sleep 0.1; done
if kill -0 "$sp" 2>/dev/null; then
    fail "run.sh still running 10 s after SIGTERM"
    kill -KILL -- "-$sp" 2>/dev/null || true
fi
wait "$sp" 2>/dev/null || true
grep -c '"result": "aborted"' "$tmp/runs.jsonl" 2>/dev/null | grep -qx 1 || fail "no line \"aborted\" in the run log"
grep -q '"result": "green"' "$tmp/runs.jsonl" 2>/dev/null && fail "aborted build logged as green"
kill -KILL -- "-$sp" 2>/dev/null || true

# SIGKILL: the folders of a killed run go with the next run, wherever it has
# its own TMPDIR; the folders of a live run and fresh logs of a red run stay
mode=kill
other="$HOME/.cache/unidaw-other"
suite () {   # suite <TMPDIR> [VAR=value ...]
    local dir="$1"; shift
    cd "$tmp" && unset UNIDAW_TESTS UNIDAW_SERIAL UNIDAW_TEST_PORT &&
        exec env TMPDIR="$dir" PATH="$tmp/bin:$PATH" UNIDAW_HEAVY_LOCK="$tmp/heavy.lock" UNIDAW_PORT_LOCK_DIR="$tmp" \
            UNIDAW_SUITE_LOG="$tmp/runs.jsonl" UNIDAW_TESTS=full "$@" bash tests/run.sh
}
wait_started () {
    for _ in $(seq 100); do [ -e "$tmp/started-A" ] && [ -e "$tmp/started-B" ] && return; sleep 0.1; done
    fail "groups did not start"
}
folders () { find "$other" -mindepth 1 -maxdepth 1 -name 'dawd-*' | wc -l; }
rm -f "$tmp"/started-*
(suite "$other" STUB_FOLDERS=1) > "$tmp/out-$mode" 2>&1 &
sp=$!
wait_started
[ "$(folders)" = 3 ] || fail "$(folders) folders of the run instead of 3 (suite, A, B)"
(suite "$HOME/.cache/unidaw-tests" STUB_QUICK=1) > "$tmp/out-next" 2>&1 || fail "run next to a live one: exit $?"
[ "$(folders)" = 3 ] || fail "folders of a live run removed, $(folders) of 3 left"
kill -KILL -- "-$sp"
wait "$sp" 2>/dev/null || true
for _ in $(seq 50); do kill -0 -- "-$sp" 2>/dev/null || break; sleep 0.1; done
[ "$(folders)" = 3 ] || fail "SIGKILL setup: $(folders) folders left instead of 3"
# the pid of a dead run now belongs to another program
mkdir -p "$other/dawd-test-run-reused" "$other/dawd-suite-red" "$other/dawd-suite-old"
echo $$ > "$other/dawd-test-run-reused/run.pid"
touch -d '4 days ago' "$other/dawd-suite-old"
(suite "$HOME/.cache/unidaw-tests" STUB_QUICK=1) > "$tmp/out-next" 2>&1 || fail "run after SIGKILL: exit $?"
[ "$(ls "$other")" = dawd-suite-red ] || fail "left after the next run: $(ls "$other" | tr '\n' ' ')"
[ -z "$(ls "$HOME/.cache/unidaw-tests")" ] || fail "a green run leaves: $(ls "$HOME/.cache/unidaw-tests")"

if [ "$fails" != 0 ]; then
    echo "check_run_abort: $fails errors"
    exit 1
fi
