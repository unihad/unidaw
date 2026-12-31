#!/usr/bin/env bash
# Checks the second run of red tests in tests/run.sh
# (docs/decisions/2026-12-24-red-tests-run-once-more.md): a copy of run.sh runs
# in a temp folder with stubs (no build; run_tests.py takes its result per
# call from the environment). Runs in tests/run.sh; exit 1 on errors.
set -e
here="$(cd "$(dirname "$0")/.." && pwd)"
tmp="$(mktemp -d "${TMPDIR:-/tmp}/dawd-rerun-XXXXXX")"
trap 'rm -rf "$tmp"' EXIT
export HOME="$tmp/home"
unset UNIDAW_TESTS UNIDAW_SERIAL UNIDAW_SKIP_ML UNIDAW_GUIDES UNIDAW_TEST_PORT UNIDAW_GROUP UNIDAW_RERUN GIT_DIR GIT_INDEX_FILE GIT_WORK_TREE

mkdir -p "$tmp/tests" "$tmp/tools" "$tmp/dawd/patches" "$tmp/bin" "$HOME"
cp "$here/tests/run.sh" "$here/tests/clean_runs.py" "$tmp/tests/"
for f in tests/check_patches.sh tests/check_run_abort.sh tests/check_hooks.sh tests/check_rerun.sh tests/check_browser.sh dawd/patches/apply.sh; do
    echo 'exit 0' > "$tmp/$f"
done
printf 'import sys\nsys.exit(0)\n' > "$tmp/tests/check_literals.py"
cp "$tmp/tests/check_literals.py" "$tmp/tests/ports_free.py"
printf '#!/bin/sh\nexit 0\n' > "$tmp/bin/cmake"; chmod +x "$tmp/bin/cmake"
# the stamp: a fixed tree, "mark" leaves a file
printf '[ "$1" = tree ] && echo t1 || touch stamped\n' > "$tmp/tools/suite_stamp.sh"
# like the real --tests: the base test before the red ones, unknown = error
cat > "$tmp/tools/affected_tests.py" <<'EOP'
import sys
if sys.argv[1] == "--groups":   # a selection with "big" is a large one
    print(2 if "big" in sys.argv[2] else 1)
    sys.exit()
assert sys.argv[1] == "--tests"
if "unknown" in sys.argv[2]:
    sys.exit(1)
print("base," + sys.argv[2])
EOP
# FIRST/FIRST_B: result line of the first run (group B); SECOND: that of the second
cat > "$tmp/tests/run_tests.py" <<'EOP'
import os, sys
second = os.environ["UNIDAW_SUITE_RESULTS"].endswith(".2")
group = os.environ.get("UNIDAW_GROUP", "")
line = os.environ["SECOND" if second else "FIRST_B" if group == "B" else "FIRST"]
with open("calls", "a") as f:
    f.write(f"{'2' if second else '1'}{group} {os.environ.get('UNIDAW_TESTS', '')}\n")
if not line:   # crashed before its summary
    sys.exit(1)
ok, total = line.split()[:2]
print(f"{ok}/{total} tests ok")
with open(os.environ["UNIDAW_SUITE_RESULTS"], "a") as f:
    f.write(line + "\n")
sys.exit(0 if ok == total and "?" not in line else 1)
EOP

fails=0
fail () { echo "  FAIL $name: $1"; fails=$((fails + 1)); }
# run <name> <exit> <second runs> <log: result tests failed failedTests flakyTests> [VAR=value ...]
run () {
    name="$1"; local want_rc="$2" want_second="$3" want_log="$4" rc=0 got; shift 4
    rm -f "$tmp/calls" "$tmp/runs.jsonl" "$tmp/stamped"
    (cd "$tmp" && env TMPDIR="$tmp" PATH="$tmp/bin:$PATH" UNIDAW_HEAVY_LOCK="$tmp/heavy.lock" UNIDAW_PORT_LOCK_DIR="$tmp" \
        UNIDAW_SUITE_LOG="$tmp/runs.jsonl" "$@" bash tests/run.sh) > "$tmp/out" 2>&1 || rc=$?
    [ "$rc" = "$want_rc" ] || { fail "exit $rc instead of $want_rc"; tail -5 "$tmp/out"; }
    [ "$(grep -c '^2' "$tmp/calls")" = "$want_second" ] || fail "second runs: $(cat "$tmp/calls")"
    got="$(python3 -c 'import json, sys
for l in open(sys.argv[1]):
    r = json.loads(l)
    print(r["result"], r["tests"], r["failed"], ",".join(sorted(r["failedTests"])) or "-", ",".join(sorted(r["flakyTests"])) or "-")' "$tmp/runs.jsonl")"
    [ "$got" = "$want_log" ] || fail "run log: $got instead of $want_log"
}

run green 0 0 "green 3 0 - -" UNIDAW_TESTS=x,y,z FIRST="3 3"
run flaky 0 1 "green 3 0 - x,y" UNIDAW_TESTS=x,y,z FIRST="1 3 x,y" SECOND="3 3"
grep -qx "2 base,x,y" "$tmp/calls" || fail "second run without what the red tests need: $(cat "$tmp/calls")"
grep -qx "3/3 tests ok" "$tmp/out" && grep -q "^Flaky.*: x,y$" "$tmp/out" || fail "summary at the end: $(tail -3 "$tmp/out")"
run "one stays red" 1 1 "red 3 1 y x" UNIDAW_TESTS=x,y,z FIRST="1 3 x,y" SECOND="2 3 y"
run "second run died" 1 1 "red 3 2 x,y -" UNIDAW_TESTS=x,y,z FIRST="1 3 x,y" SECOND=
run "instance died" 1 0 "red 2 1 - -" UNIDAW_TESTS=x,y,z FIRST="1 2 ?"
run "no summary" 1 0 "red 0 0 - -" UNIDAW_TESTS=x,y,z FIRST=
run "unknown name" 1 0 "red 3 1 unknown -" UNIDAW_TESTS=x,y,z FIRST="2 3 unknown"
run "switched off" 1 0 "red 3 1 x -" UNIDAW_TESTS=x,y,z UNIDAW_RERUN=0 FIRST="2 3 x"
# the full suite in two groups (either may end first, so names are sorted): one second run for the red tests of both
run "full, flaky" 0 1 "green 7 0 - x,y" UNIDAW_TESTS=full FIRST="2 3 x" FIRST_B="3 4 y" SECOND="3 3"
[ -e "$tmp/stamped" ] || fail "green in the end, but no stamp"
run "full, red" 1 1 "red 7 1 x -" UNIDAW_TESTS=full FIRST="2 3 x" FIRST_B="4 4" SECOND="1 2 x"
[ ! -e "$tmp/stamped" ] || fail "red, but stamped"
# a large selection too; UNIDAW_SERIAL=1 keeps it on one instance
run "large, flaky" 0 1 "green 7 0 - x,y" UNIDAW_TESTS=x,y,big FIRST="2 3 x" FIRST_B="3 4 y" SECOND="3 3"
[ "$(grep '^1' "$tmp/calls" | sort)" = $'1A x,y,big\n1B x,y,big' ] || fail "groups of the first run: $(cat "$tmp/calls")"
[ -e "$tmp/stamped" ] || fail "selection green in the end, but no stamp"
run "large, serial" 0 0 "green 3 0 - -" UNIDAW_TESTS=x,y,big UNIDAW_SERIAL=1 FIRST="3 3"
grep -qx "1 x,y,big" "$tmp/calls" || fail "not on one instance: $(cat "$tmp/calls")"
[ ! -e "$tmp/stamped" ] || fail "UNIDAW_SERIAL=1, but stamped"
run "full, group B crashed" 1 0 "red 3 1 x -" UNIDAW_TESTS=full FIRST="2 3 x" FIRST_B=

if [ "$fails" != 0 ]; then
    echo "check_rerun: $fails errors"
    exit 1
fi
