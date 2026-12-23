#!/usr/bin/env bash
# Checks the git hooks (tools/hooks/, tools/install_hooks.sh,
# tools/suite_stamp.sh) on a throwaway repo with a stub tests/run.sh that
# only notes what it was asked to run
# (docs/decisions/2026-12-05-targeted-tests-on-commit-full-suite-before-push.md,
# docs/decisions/2026-12-14-push-runs-affected-tests.md).
# Runs in tests/run.sh; exit 1 on errors.
set -e
here="$(cd "$(dirname "$0")/.." && pwd)"
tmp="$(mktemp -d "${TMPDIR:-/tmp}/unidaw-hooks-XXXXXX")"
trap 'rm -rf "$tmp"' EXIT
r="$tmp/repo"
export LOG="$tmp/runs" STUB_RC=0
export GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@localhost GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@localhost
unset UNIDAW_TESTS UNIDAW_SKIP_ML UNIDAW_SERIAL UNIDAW_COMMIT_TESTS UNIDAW_TEST_PORT UNIDAW_SUITE_REASON GIT_DIR GIT_INDEX_FILE GIT_WORK_TREE

mkdir -p "$r/tests" "$r/tools/hooks" "$r/docs" "$r/dawd/source/ops"
cp "$here/tools/suite_stamp.sh" "$here/tools/install_hooks.sh" "$here/tools/affected_tests.py" "$r/tools/"
cp "$here/tools/hooks/pre-commit" "$here/tools/hooks/pre-push" "$here/tools/hooks/commit_tests.py" "$here/tools/hooks/push_tests.py" "$here/tools/hooks/docs_only.sh" "$r/tools/hooks/"
cat > "$r/tests/run.sh" <<'EOF'
cd "$(dirname "$0")/.."
echo "tests=${UNIDAW_TESTS-} skip_ml=${UNIDAW_SKIP_ML-}" >> "$LOG"
echo "${UNIDAW_SUITE_REASON-}" > "$LOG.reason"
if [ "$STUB_RC" = 0 ] && [ -z "$UNIDAW_TESTS" ] && [ "$UNIDAW_SKIP_ML" != 1 ]; then
    bash tools/suite_stamp.sh mark "$(bash tools/suite_stamp.sh tree)"
fi
exit "$STUB_RC"
EOF
cat > "$r/tests/run_tests.py" <<'EOF'
@t("health")
def _():
    a = 1


@t("alpha")
def _():
    api("opAlpha")


@t("beta")
def _():
    a = 1
    b = 2
EOF
echo a > "$r/dawd/source/A.cpp"
# the mapping of source files to tests (tools/affected_tests.py): the
# handler of opAlpha -> the test alpha; Stems.cpp (ML code) -> beta;
# tools/x.txt -> no test; any other file -> full
cat > "$r/dawd/source/OpRegistry.cpp" <<'EOF'
    { "opAlpha", "test", false, opAlpha },
EOF
cat > "$r/dawd/source/ops/Alpha.cpp" <<'EOF'
namespace dawd
{
    juce::var opAlpha (Ctx& ctx)
    {
        return 1;
    }
}
EOF
cat > "$r/tests/test_map.txt" <<'EOF'
tests/run_tests.py            touched
dawd/source/ops/Alpha.cpp     code
dawd/source/ops/Stems.cpp     beta
tools/x.txt                   none
**                            full
EOF
echo a > "$r/docs/x.md"
echo a > "$r/README.md"
echo a > "$r/THIRD_PARTY_LICENSES.md"
mkdir -p "$r/dawd/plugin-profiles/notes" "$r/recipes"
echo a > "$r/dawd/plugin-profiles/notes/p.md"
echo a > "$r/recipes/README.md"
cd "$r"
git init -q -b main .
git add -A
git commit -q -m base
base="$(git rev-parse HEAD)"

fails=0
fail () { echo "  FAIL $1"; fails=$((fails + 1)); }
runs () { cat "$LOG" 2>/dev/null; }
hook () {   # hook <name> [stdin] [args] — output in $tmp/out, exit code in $rc
    : > "$LOG"
    rc=0
    printf '%s\n' "${2:-}" | bash "tools/hooks/$1" "${@:3}" > "$tmp/out" 2>&1 || rc=$?
}

# --- pre-commit ---------------------------------------------------------
git checkout -q -b feature
echo b > docs/x.md; git add docs/x.md
hook pre-commit
[ "$rc" = 0 ] && [ -z "$(runs)" ] || fail "docs only: no suite (rc $rc, $(runs))"
git commit -q --no-verify -m docs
echo b > README.md; git add README.md
hook pre-commit
[ "$rc" = 0 ] && [ -z "$(runs)" ] || fail "README.md only: no suite (rc $rc, $(runs))"
git commit -q --no-verify -m readme
readme="$(git rev-parse HEAD)"
for f in THIRD_PARTY_LICENSES.md dawd/plugin-profiles/notes/p.md recipes/README.md; do
    echo b > "$f"; git add "$f"
    hook pre-commit
    [ -n "$(runs)" ] || fail "$f is read at runtime: suite (rc $rc)"
    git reset -q "$f"; git checkout -q -- "$f"
done

sed -i 's/b = 2/b = 3/' tests/run_tests.py
echo b > dawd/source/A.cpp
git add -A
hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,beta skip_ml=" ] || fail "branch: targeted tests, got: $(runs)"
[ "$(cat "$LOG.reason")" = pre-commit ] || fail "pre-commit: reason for the run log, got: $(cat "$LOG.reason")"
UNIDAW_COMMIT_TESTS=gamma,health hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,beta,gamma skip_ml=" ] || fail "UNIDAW_COMMIT_TESTS, got: $(runs)"
echo b > dawd/source/ops/Stems.cpp; git add -A
hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,beta,ml skip_ml=" ] || fail "ML code: ml, got: $(runs)"
git reset -q dawd/source/ops/Stems.cpp; rm dawd/source/ops/Stems.cpp
# a mapped source file alone: exactly its tests plus the base; A.cpp above
# is `full` in the mapping and adds none (the full suite runs before the push)
git stash -q
sed -i 's/return 1;/return 2;/' dawd/source/ops/Alpha.cpp; git add -A
hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,alpha skip_ml=" ] || fail "mapped file: its tests, got: $(runs)"
UNIDAW_COMMIT_TESTS=gamma hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,alpha,gamma skip_ml=" ] || fail "mapped file + UNIDAW_COMMIT_TESTS, got: $(runs)"
echo "    // unstaged" >> dawd/source/ops/Alpha.cpp
hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,alpha skip_ml=" ] || fail "mapped file with an unstaged change: the staged state, got: $(runs)"
git checkout -q -- dawd/source/ops/Alpha.cpp
git stash pop -q; git checkout -q -- dawd/source/A.cpp
sed -i 's/return 1;/return 2;/' dawd/source/ops/Alpha.cpp; git add -A
hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,alpha,beta skip_ml=" ] || fail "mapped file + run_tests.py, got: $(runs)"
echo b > dawd/source/A.cpp; git add -A
hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,beta skip_ml=" ] && grep -q "mapping says full suite" "$tmp/out" ||
    fail "mapped file + central file: no mapped tests, with a note, got: $(runs)"
git reset -q dawd/source/ops/Alpha.cpp; git checkout -q -- dawd/source/ops/Alpha.cpp
STUB_RC=1 hook pre-commit
[ "$rc" = 1 ] || fail "red targeted test does not block the commit"

# a green full run of the staged state: no suite at the commit
bash tests/run.sh
hook pre-commit
[ "$rc" = 0 ] && [ -z "$(runs)" ] && grep -q "schon grün" "$tmp/out" || fail "green stamp: no suite (rc $rc, $(runs))"
git commit -q --no-verify -m change
head="$(git rev-parse HEAD)"

git checkout -q main
echo c > dawd/source/A.cpp; git add -A
hook pre-commit
[ "$(runs)" = "tests= skip_ml=1" ] || fail "main: full suite without ML, got: $(runs)"
git checkout -q -- . 2>/dev/null; git reset -q --hard
git checkout -q feature

# --- pre-push -----------------------------------------------------------
push="refs/heads/feature $head refs/heads/feature $base"
hook pre-push "$push"
[ "$rc" = 0 ] && [ -z "$(runs)" ] || fail "push with green stamp: no suite (rc $rc, $(runs))"
rm -f "$(git rev-parse --git-path unidaw-suite-green)"
hook pre-push "$push"
[ "$rc" = 0 ] && [ "$(runs)" = "tests= skip_ml=" ] || fail "push without stamp: full suite (rc $rc, $(runs))"
[ "$(cat "$LOG.reason")" = pre-push ] || fail "pre-push: reason for the run log, got: $(cat "$LOG.reason")"
hook pre-push "$push"
[ "$rc" = 0 ] && [ -z "$(runs)" ] || fail "second push: stamp from the run (rc $rc, $(runs))"
rm -f "$(git rev-parse --git-path unidaw-suite-green)"
STUB_RC=1 hook pre-push "$push"
[ "$rc" = 1 ] || fail "red full suite does not block the push"
echo d > dawd/source/A.cpp
hook pre-push "$push"
[ "$rc" = 1 ] && [ -z "$(runs)" ] || fail "other working tree: refuse without suite (rc $rc, $(runs))"
git checkout -q -- dawd/source/A.cpp
UNIDAW_SKIP_ML=1 UNIDAW_TESTS=x hook pre-push "$push"
[ "$(runs)" = "tests= skip_ml=" ] || fail "push: full suite ignores UNIDAW_TESTS/UNIDAW_SKIP_ML, got: $(runs)"
hook pre-push "refs/heads/main $head refs/heads/main $base"
[ "$rc" = 0 ] && [ "$(runs)" = "tests=health,treeSeed_fields,ml skip_ml=" ] || fail "push to main: ML tests (rc $rc, $(runs))"
hook pre-push "refs/heads/feature $readme refs/heads/feature $base"
[ "$rc" = 0 ] && [ -z "$(runs)" ] || fail "push docs and README.md only: no suite (rc $rc, $(runs))"

# push of a branch without stamp: only the tests of its change against
# <remote>/main (merge base .. branch), the full suite where the mapping says so
zero=0000000000000000000000000000000000000000
git update-ref refs/remotes/origin/main "$base"
git checkout -q -b mapped "$base"
sed -i 's/return 1;/return 2;/' dawd/source/ops/Alpha.cpp
git commit -q --no-verify -am alpha
m="$(git rev-parse HEAD)"
hook pre-push "refs/heads/mapped $m refs/heads/mapped $zero" origin
[ "$rc" = 0 ] && [ "$(runs)" = "tests=health,alpha skip_ml=" ] ||
    fail "push of a mapped change: its tests (rc $rc, $(runs))"
UNIDAW_SKIP_ML=1 UNIDAW_TESTS=x hook pre-push "refs/heads/mapped $m refs/heads/mapped $zero" origin
[ "$(runs)" = "tests=health,alpha skip_ml=" ] || fail "push: tests ignore UNIDAW_TESTS/UNIDAW_SKIP_ML, got: $(runs)"
STUB_RC=1 hook pre-push "refs/heads/mapped $m refs/heads/mapped $zero" origin
[ "$rc" = 1 ] || fail "red mapped test does not block the push"
hook pre-push "refs/heads/mapped $m refs/heads/mapped $zero" elsewhere
[ "$(runs)" = "tests= skip_ml=" ] || fail "push without <remote>/main: full suite, got: $(runs)"
rm -f "$(git rev-parse --git-path unidaw-suite-green)"   # the full run above stamped this tree
other="$(git commit-tree -p "$base" -m same "$(git rev-parse HEAD^{tree})")"
hook pre-push "refs/heads/other $other refs/heads/other $zero" origin
[ "$(runs)" = "tests= skip_ml=" ] || fail "pushed commit is not HEAD: full suite, got: $(runs)"
rm -f "$(git rev-parse --git-path unidaw-suite-green)"
# main moves on with a central file and is merged into the branch (resync):
# the push still tests only the change of the branch
git checkout -q main
echo m > dawd/source/A.cpp; git commit -q --no-verify -am main-moves
git update-ref refs/remotes/origin/main "$(git rev-parse HEAD)"
git checkout -q mapped
git merge -q --no-edit main
m="$(git rev-parse HEAD)"
hook pre-push "refs/heads/mapped $m refs/heads/mapped $zero" origin
[ "$(runs)" = "tests=health,alpha skip_ml=" ] || fail "push after merging main: tests of the branch, got: $(runs)"
echo m2 > dawd/source/A.cpp; git commit -q --no-verify -am central
m="$(git rev-parse HEAD)"
hook pre-push "refs/heads/mapped $m refs/heads/mapped $zero" origin
[ "$(runs)" = "tests= skip_ml=" ] || fail "push with a central file: full suite, got: $(runs)"
git checkout -q -b ml main
echo s > dawd/source/ops/Stems.cpp; git add -A; git commit -q --no-verify -m ml
hook pre-push "refs/heads/ml $(git rev-parse HEAD) refs/heads/ml $zero" origin
[ "$(runs)" = "tests=health,beta,ml skip_ml=" ] || fail "push with ML code: ml, got: $(runs)"
git checkout -q -b nontest main
echo x > tools/x.txt; git add -A; git commit -q --no-verify -m x
hook pre-push "refs/heads/nontest $(git rev-parse HEAD) refs/heads/nontest $zero" origin
[ "$rc" = 0 ] && [ "$(runs)" = "tests=health,treeSeed_fields skip_ml=" ] || fail "push of a file without tests: base tests (rc $rc, $(runs))"
git checkout -q feature
git update-ref -d refs/remotes/origin/main

# --- install_hooks.sh ---------------------------------------------------
hooks="$(git rev-parse --path-format=absolute --git-common-dir)/hooks"
printf '#!/bin/sh\necho legacy-hook\n' > "$hooks/pre-commit"
bash tools/install_hooks.sh > /dev/null
grep -q legacy-hook "$hooks/pre-commit.legacy" || fail "install: old hook not kept as .legacy"
grep -q "tools/install_hooks.sh" "$hooks/pre-commit" && [ -x "$hooks/pre-push" ] || fail "install: no stubs"
[ -z "$(bash tools/install_hooks.sh)" ] || fail "install: second run changes something"
grep -q legacy-hook "$hooks/pre-commit.legacy" || fail "install: second run lost the .legacy hook"
: > "$LOG"
echo e > dawd/source/A.cpp; git add -A
git commit -q -m stub > "$tmp/out" 2>&1 || fail "commit through the stub"
[ "$(runs)" = "tests=health,treeSeed_fields skip_ml=" ] || fail "stub runs tools/hooks/pre-commit, got: $(runs)"
mkdir "$tmp/old"; git -C "$tmp/old" init -q
[ "$(cd "$tmp/old" && bash "$hooks/pre-commit")" = legacy-hook ] || fail "checkout without tools/hooks: legacy hook"

# --- the stamp of the real tests/run.sh (no build, run_tests.py stubbed) ---
f="$tmp/full"
mkdir -p "$f/tests" "$f/tools" "$f/dawd/patches" "$f/bin"
cp "$here/tests/run.sh" "$here/tests/clean_runs.py" "$f/tests/"
cp "$here/tools/suite_stamp.sh" "$f/tools/"
for s in tests/check_patches.sh tests/check_run_abort.sh tests/check_hooks.sh tests/check_browser.sh dawd/patches/apply.sh; do
    echo 'exit 0' > "$f/$s"
done
printf 'import sys\nsys.exit(0)\n' > "$f/tests/check_literals.py"
cp "$f/tests/check_literals.py" "$f/tests/ports_free.py"
printf '#!/bin/sh\nexit 0\n' > "$f/bin/cmake"; chmod +x "$f/bin/cmake"
cat > "$f/tests/run_tests.py" <<'EOF'
import os, sys
rc = int(os.environ.get("STUB_RC", "0")) if os.environ.get("UNIDAW_GROUP") == "B" else 0
print("1/1 tests ok")
open(os.environ["UNIDAW_SUITE_RESULTS"], "a").write(f"{1 - rc} 1\n")
sys.exit(rc)
EOF
git -C "$f" init -q -b main
git -C "$f" add -A; git -C "$f" commit -q --no-verify -m base
fstamp="$f/.git/unidaw-suite-green"
flog="$tmp/suite-runs.jsonl"
full () { (cd "$f" && TMPDIR="$tmp" UNIDAW_SUITE_LOG="$flog" PATH="$f/bin:$PATH" UNIDAW_HEAVY_LOCK="$tmp/heavy.lock" UNIDAW_PORT_LOCK_DIR="$tmp" bash tests/run.sh) > "$tmp/out" 2>&1; }
echo x > "$f/untracked.txt"
full || fail "run.sh with stubs: exit $?"
[ "$(cat "$fstamp" 2>/dev/null)" = "$(bash "$f/tools/suite_stamp.sh" tree)" ] || fail "run.sh: green full run stamps the working tree"
grep -q "Full suite green for this state" "$tmp/out" || fail "run.sh: no line about the stamp"
rm -f "$fstamp"
UNIDAW_SKIP_ML=1 full; [ ! -e "$fstamp" ] || fail "run.sh: UNIDAW_SKIP_ML=1 must not stamp"
STUB_RC=1 full || true; [ ! -e "$fstamp" ] || fail "run.sh: red run must not stamp"
# Without a working browser a full run stops (tests/check_browser.sh); a run
# of some tests does not need it, UNIDAW_TESTS=...,ui does
echo 'echo "no browser" >&2; exit 1' > "$f/tests/check_browser.sh"
full && fail "run.sh: full run without browser must fail"
[ ! -e "$fstamp" ] || fail "run.sh: full run without browser must not stamp"
UNIDAW_TESTS=health full || fail "run.sh: UNIDAW_TESTS=health needs no browser"
UNIDAW_TESTS=health,ui full && fail "run.sh: UNIDAW_TESTS=...,ui without browser must fail"
echo 'exit 0' > "$f/tests/check_browser.sh"
UNIDAW_SUITE_REASON=pre-push UNIDAW_TESTS=health full || fail "run.sh: UNIDAW_TESTS=health with a reason"

# --- run log: one JSON line per run of tests/run.sh, summary ----------------
python3 - "$flog" <<'EOF' || fail "run.sh: run log"
import json, sys
runs = [json.loads(l) for l in open(sys.argv[1])]
want = [  # reason, selection, skipMl, tests, failed, result
    ("manual", "full", False, 2, 0, "green"),
    ("manual", "full", True, 2, 0, "green"),
    ("manual", "full", False, 2, 1, "red"),
    ("manual", "full", False, 0, 0, "red"),
    ("manual", "health", False, 1, 0, "green"),
    ("manual", "health,ui", False, 0, 0, "red"),
    ("pre-push", "health", False, 1, 0, "green"),
]
got = [(r["reason"], r["selection"], r["skipMl"], r["tests"], r["failed"], r["result"]) for r in runs]
assert got == want, f"run log:\n{got}\nwant:\n{want}"
for r in runs:
    assert r["branch"] == "main" and isinstance(r["seconds"], int) and r["time"][:2] == "20", r
EOF
python3 "$here/tools/suite_runs.py" --log "$flog" > "$tmp/summary" || fail "suite_runs.py: exit $?"
today="$(date +%F)"
grep -qE "^$today +manual +6 +4 +3 +0 " "$tmp/summary" && grep -qE "^$today +pre-push +1 +0 +0 +0 " "$tmp/summary" &&
    grep -qE "^total +all +7 +4 +3 +0 " "$tmp/summary" || { fail "suite_runs.py: runs per day and reason"; cat "$tmp/summary"; }
[ "$(python3 "$here/tools/suite_runs.py" --log "$tmp/none.jsonl")" = "no run log yet: $tmp/none.jsonl" ] || fail "suite_runs.py: missing log"

# --- tree sees a change in the same second as the index write ------------
# Git compares mtimes in whole seconds here; an entry whose mtime is not
# older than the index file is "racy" and gets hashed again. A file changed
# with the same size in the second of the last index write shows up only
# through that rule — the copy of the index in suite_stamp.sh must keep the
# mtime. File and index get a fixed second; ctime is ignored, so the case
# does not depend on when the current second ends.
s="$tmp/racy"
mkdir -p "$s/tools"
cp "$here/tools/suite_stamp.sh" "$s/tools/"
git -C "$s" init -q -b main
git -C "$s" config core.trustctime false
sec=$(( $(date +%s) - 100 ))
echo x > "$s/F"; touch -d "@$sec" "$s/F"
git -C "$s" add -A; git -C "$s" commit -q --no-verify -m base
clean="$(bash "$s/tools/suite_stamp.sh" tree)"
echo y > "$s/F"; touch -d "@$sec" "$s/F" "$s/.git/index"
[ "$(bash "$s/tools/suite_stamp.sh" tree)" != "$clean" ] || fail "tree: change in the second of the index write not seen"
[ -n "$(git -C "$s" diff --name-only)" ] || fail "racy setup: git itself does not see the change"

if [ "$fails" != 0 ]; then
    echo "check_hooks: $fails errors"
    exit 1
fi
