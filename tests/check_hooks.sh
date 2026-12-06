#!/usr/bin/env bash
# Checks the git hooks (tools/hooks/, tools/install_hooks.sh,
# tools/suite_stamp.sh) on a throwaway repo with a stub tests/run.sh that
# only notes what it was asked to run
# (docs/decisions/2026-12-05-targeted-tests-on-commit-full-suite-before-push.md).
# Runs in tests/run.sh; exit 1 on errors.
set -e
here="$(cd "$(dirname "$0")/.." && pwd)"
tmp="$(mktemp -d "${TMPDIR:-/tmp}/unidaw-hooks-XXXXXX")"
trap 'rm -rf "$tmp"' EXIT
r="$tmp/repo"
export LOG="$tmp/runs" STUB_RC=0
export GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@localhost GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@localhost
unset UNIDAW_TESTS UNIDAW_SKIP_ML UNIDAW_SERIAL UNIDAW_COMMIT_TESTS UNIDAW_TEST_PORT GIT_DIR GIT_INDEX_FILE GIT_WORK_TREE

mkdir -p "$r/tests" "$r/tools/hooks" "$r/docs" "$r/dawd/source/ops"
cp "$here/tools/suite_stamp.sh" "$here/tools/install_hooks.sh" "$r/tools/"
cp "$here/tools/hooks/pre-commit" "$here/tools/hooks/pre-push" "$here/tools/hooks/commit_tests.py" "$r/tools/hooks/"
cat > "$r/tests/run.sh" <<'EOF'
cd "$(dirname "$0")/.."
echo "tests=${UNIDAW_TESTS-} skip_ml=${UNIDAW_SKIP_ML-}" >> "$LOG"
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
    a = 1


@t("beta")
def _():
    a = 1
    b = 2
EOF
echo a > "$r/dawd/source/A.cpp"
echo a > "$r/docs/x.md"
cd "$r"
git init -q -b main .
git add -A
git commit -q -m base
base="$(git rev-parse HEAD)"

fails=0
fail () { echo "  FAIL $1"; fails=$((fails + 1)); }
runs () { cat "$LOG" 2>/dev/null; }
hook () {   # hook <name> [stdin] — output in $tmp/out, exit code in $rc
    : > "$LOG"
    rc=0
    printf '%s\n' "${2:-}" | bash "tools/hooks/$1" > "$tmp/out" 2>&1 || rc=$?
}

# --- pre-commit ---------------------------------------------------------
git checkout -q -b feature
echo b > docs/x.md; git add docs/x.md
hook pre-commit
[ "$rc" = 0 ] && [ -z "$(runs)" ] || fail "docs only: no suite (rc $rc, $(runs))"
git commit -q --no-verify -m docs

sed -i 's/b = 2/b = 3/' tests/run_tests.py
echo b > dawd/source/A.cpp
git add -A
hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,beta skip_ml=" ] || fail "branch: targeted tests, got: $(runs)"
UNIDAW_COMMIT_TESTS=gamma,health hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,beta,gamma skip_ml=" ] || fail "UNIDAW_COMMIT_TESTS, got: $(runs)"
echo b > dawd/source/ops/Stems.cpp; git add -A
hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,beta,ml skip_ml=" ] || fail "ML code: ml, got: $(runs)"
git reset -q dawd/source/ops/Stems.cpp; rm dawd/source/ops/Stems.cpp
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
docs="$(git rev-parse HEAD~1)"
hook pre-push "refs/heads/feature $docs refs/heads/feature $base"
[ "$rc" = 0 ] && [ -z "$(runs)" ] || fail "push docs only: no suite (rc $rc, $(runs))"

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
cp "$here/tests/run.sh" "$f/tests/run.sh"
cp "$here/tools/suite_stamp.sh" "$f/tools/"
for s in tests/check_patches.sh tests/check_run_abort.sh tests/check_hooks.sh dawd/patches/apply.sh; do
    echo 'exit 0' > "$f/$s"
done
printf 'import sys\nsys.exit(0)\n' > "$f/tests/check_literals.py"
cp "$f/tests/check_literals.py" "$f/tests/ports_free.py"
printf '#!/bin/sh\nexit 0\n' > "$f/bin/cmake"; chmod +x "$f/bin/cmake"
cat > "$f/tests/run_tests.py" <<'EOF'
import os, sys
print("1/1 tests ok")
sys.exit(int(os.environ.get("STUB_RC", "0")) if os.environ["UNIDAW_GROUP"] == "B" else 0)
EOF
git -C "$f" init -q -b main
git -C "$f" add -A; git -C "$f" commit -q --no-verify -m base
fstamp="$f/.git/unidaw-suite-green"
full () { (cd "$f" && TMPDIR="$tmp" PATH="$f/bin:$PATH" UNIDAW_HEAVY_LOCK="$tmp/heavy.lock" bash tests/run.sh) > "$tmp/out" 2>&1; }
echo x > "$f/untracked.txt"
full || fail "run.sh with stubs: exit $?"
[ "$(cat "$fstamp" 2>/dev/null)" = "$(bash "$f/tools/suite_stamp.sh" tree)" ] || fail "run.sh: green full run stamps the working tree"
grep -q "Full suite green for this state" "$tmp/out" || fail "run.sh: no line about the stamp"
rm -f "$fstamp"
UNIDAW_SKIP_ML=1 full; [ ! -e "$fstamp" ] || fail "run.sh: UNIDAW_SKIP_ML=1 must not stamp"
STUB_RC=1 full || true; [ ! -e "$fstamp" ] || fail "run.sh: red run must not stamp"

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
