#!/usr/bin/env bash
# Checks that SIGTERM ends tests/run.sh cleanly: a copy of run.sh runs in a
# temp folder with stubs (no build, run_tests.py loops until SIGTERM), once
# SIGTERM goes to the run.sh process alone, once to its whole process group.
# Expected each time: both groups got SIGTERM, exit 130, exactly one line
# "Suite abgebrochen", no "not a child of this shell" loop, nothing of the
# group left. The copy takes its own heavy lock (UNIDAW_HEAVY_LOCK), so it
# never waits for a real build or ML test elsewhere on the machine.
# Runs in tests/run.sh; exit 1 on errors.
set -e
here="$(cd "$(dirname "$0")/.." && pwd)"
tmp="$(mktemp -d "${TMPDIR:-/tmp}/dawd-run-abort-XXXXXX")"
trap 'rm -rf "$tmp"' EXIT

mkdir -p "$tmp/tests" "$tmp/dawd/patches" "$tmp/bin"
cp "$here/tests/run.sh" "$tmp/tests/run.sh"
for f in tests/check_patches.sh tests/check_run_abort.sh tests/check_hooks.sh dawd/patches/apply.sh; do
    echo 'exit 0' > "$tmp/$f"
done
printf 'import sys\nsys.exit(0)\n' > "$tmp/tests/check_literals.py"
cp "$tmp/tests/check_literals.py" "$tmp/tests/ports_free.py"
printf '#!/bin/sh\nexit 0\n' > "$tmp/bin/cmake"; chmod +x "$tmp/bin/cmake"
cat > "$tmp/tests/run_tests.py" <<'EOF'
import os, signal, sys, time
g = os.environ["UNIDAW_GROUP"]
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
for mode in pid group; do
    rm -f "$tmp"/started-* "$tmp"/term-*
    (cd "$tmp" && unset UNIDAW_TESTS UNIDAW_SERIAL UNIDAW_TEST_PORT &&
        TMPDIR="$tmp" PATH="$tmp/bin:$PATH" UNIDAW_HEAVY_LOCK="$tmp/heavy.lock" \
        exec bash tests/run.sh) > "$tmp/out-$mode" 2>&1 &
    sp=$!
    for _ in $(seq 100); do
        [ -e "$tmp/started-A" ] && [ -e "$tmp/started-B" ] && break
        sleep 0.1
    done
    [ -e "$tmp/started-A" ] && [ -e "$tmp/started-B" ] || fail "groups did not start"
    sleep 0.5
    if [ "$mode" = pid ]; then kill -TERM "$sp"; else kill -TERM -- "-$sp"; fi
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
    [ -e "$tmp/term-A" ] && [ -e "$tmp/term-B" ] || fail "not both groups got SIGTERM"
    for _ in $(seq 30); do kill -0 -- "-$sp" 2>/dev/null || break; sleep 0.1; done
    if kill -0 -- "-$sp" 2>/dev/null; then
        fail "processes of the run left after 3 s"
        kill -KILL -- "-$sp" 2>/dev/null || true
    fi
    [ "$fails" = 0 ] || { echo "  output ($mode):"; tr -d '\0' < "$tmp/out-$mode" | grep -v '^\[' | head -5; }
done

if [ "$fails" != 0 ]; then
    echo "check_run_abort: $fails errors"
    exit 1
fi
