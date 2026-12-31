#!/usr/bin/env bash
# Checks the git hooks (tools/hooks/, tools/install_hooks.sh,
# tools/suite_stamp.sh) on a throwaway repo with a stub tests/run.sh that
# only notes what it was asked to run: the affected tests, "none" (only the
# build) where none is known, never the full suite. Then the real tests/run.sh
# with stubs: only UNIDAW_TESTS=full runs the full suite
# (docs/decisions/2026-12-24-full-suite-only-at-night.md,
# docs/decisions/2026-12-14-push-runs-affected-tests.md).
# Runs in tests/run.sh; exit 1 on errors.
set -e
here="$(cd "$(dirname "$0")/.." && pwd)"
tmp="$(mktemp -d "${TMPDIR:-/tmp}/unidaw-hooks-XXXXXX")"
trap 'rm -rf "$tmp"' EXIT
r="$tmp/repo"
export LOG="$tmp/runs" STUB_RC=0
export GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@localhost GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@localhost
# the switches of the calling run must not reach the runs checked here (with
# UNIDAW_GUIDES run.sh notes nothing as green)
unset UNIDAW_TESTS UNIDAW_SKIP_ML UNIDAW_SERIAL UNIDAW_GUIDES UNIDAW_COMMIT_TESTS UNIDAW_TEST_PORT UNIDAW_SUITE_REASON UNIDAW_TESTS_COVER GIT_DIR GIT_INDEX_FILE GIT_WORK_TREE

mkdir -p "$r/tests" "$r/tools/hooks" "$r/docs" "$r/dawd/source/ops"
cp "$here/tools/suite_stamp.sh" "$here/tools/install_hooks.sh" "$here/tools/affected_tests.py" "$r/tools/"
cp "$here/tools/hooks/pre-commit" "$here/tools/hooks/pre-push" "$here/tools/hooks/commit_tests.py" "$here/tools/hooks/push_tests.py" "$here/tools/hooks/merge_tests.py" "$here/tools/hooks/docs_only.sh" "$r/tools/hooks/"
cat > "$r/tests/run.sh" <<'EOF'
cd "$(dirname "$0")/.."
echo "tests=${UNIDAW_TESTS-} skip_ml=${UNIDAW_SKIP_ML-}" >> "$LOG"
echo "${UNIDAW_SUITE_REASON-}" > "$LOG.reason"
# like the real one, but a selection only with STUB_STAMP=1: most checks
# below run a hook several times on the same state
if [ "$STUB_RC" = 0 ] && { [ "$UNIDAW_TESTS" = full ] || [ "${STUB_STAMP-}" = 1 ]; }; then
    bash tools/suite_stamp.sh mark "$(bash tools/suite_stamp.sh tree)" "$UNIDAW_TESTS${UNIDAW_TESTS_COVER:+,$UNIDAW_TESTS_COVER}"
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
[ "$(runs)" = "tests=health,treeSeed_fields,beta skip_ml=" ] || fail "ML code: the ML tests wait for the push, got: $(runs)"
git reset -q dawd/source/ops/Stems.cpp; rm dawd/source/ops/Stems.cpp
# a mapped source file alone: exactly its tests plus the base; A.cpp above
# is `full` in the mapping and adds none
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
[ "$(runs)" = "tests=health,treeSeed_fields,alpha,beta skip_ml=" ] && grep -q "no tests for dawd/source/A.cpp" "$tmp/out" ||
    fail "mapped file + central file: the mapped tests, with a note, got: $(runs)"
git reset -q dawd/source/ops/Alpha.cpp; git checkout -q -- dawd/source/ops/Alpha.cpp
# only a central file, only a file without tests, only the build file: build, no tests
git stash -q
for f in dawd/source/A.cpp tools/x.txt dawd/CMakeLists.txt; do
    echo z > "$f"; git add "$f"
    hook pre-commit
    [ "$rc" = 0 ] && [ "$(runs)" = "tests=none skip_ml=" ] || fail "only $f: build without tests (rc $rc, $(runs))"
    git reset -q --hard
done
echo z > dawd/source/A.cpp; git add -A
STUB_RC=1 hook pre-commit
[ "$rc" = 1 ] || fail "red build does not block the commit"
git reset -q --hard
git stash pop -q; git add -A
STUB_RC=1 hook pre-commit
[ "$rc" = 1 ] || fail "red targeted test does not block the commit"

# a green full run of the staged state: no suite at the commit
UNIDAW_TESTS=full bash tests/run.sh
hook pre-commit
[ "$rc" = 0 ] && [ -z "$(runs)" ] && grep -q "schon grün" "$tmp/out" || fail "green stamp: no suite (rc $rc, $(runs))"
git commit -q --no-verify -m change
head="$(git rev-parse HEAD)"

git checkout -q main
echo c > dawd/source/A.cpp; git add -A
hook pre-commit
[ "$(runs)" = "tests=none skip_ml=" ] || fail "main, central file: build without tests, got: $(runs)"
sed -i 's/return 1;/return 2;/' dawd/source/ops/Alpha.cpp; git add -A
hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,alpha skip_ml=" ] || fail "main: targeted tests, got: $(runs)"
git checkout -q -- . 2>/dev/null; git reset -q --hard
git checkout -q feature

# --- pre-push -----------------------------------------------------------
push="refs/heads/feature $head refs/heads/feature $base"
hook pre-push "$push"
[ "$rc" = 0 ] && [ -z "$(runs)" ] || fail "push with green stamp: no suite (rc $rc, $(runs))"
rm -f "$(git rev-parse --git-path unidaw-suite-green)"
hook pre-push "$push"
[ "$rc" = 1 ] && [ -z "$(runs)" ] && grep -q "git fetch" "$tmp/out" || fail "push without stamp and <remote>/main: refused (rc $rc, $(runs))"
git update-ref refs/remotes/origin/main HEAD^
hook pre-push "$push"
[ "$rc" = 0 ] && [ "$(runs)" = "tests=health,beta skip_ml=" ] || fail "push without stamp: the tests of the branch (rc $rc, $(runs))"
[ "$(cat "$LOG.reason")" = pre-push ] || fail "pre-push: reason for the run log, got: $(cat "$LOG.reason")"
STUB_RC=1 hook pre-push "$push"
[ "$rc" = 1 ] || fail "red build does not block the push"
echo d > dawd/source/A.cpp
hook pre-push "$push"
[ "$rc" = 1 ] && [ -z "$(runs)" ] || fail "other working tree: refuse without suite (rc $rc, $(runs))"
git checkout -q -- dawd/source/A.cpp
UNIDAW_TESTS=full hook pre-push "$push"
[ "$(runs)" = "tests=health,beta skip_ml=" ] || fail "push: UNIDAW_TESTS=full from outside does not count, got: $(runs)"
hook pre-push "refs/heads/main $head refs/heads/main $base"
[ "$rc" = 0 ] && [ "$(runs)" = "tests=health,treeSeed_fields,ml skip_ml=" ] || fail "push to main: ML tests (rc $rc, $(runs))"
hook pre-push "refs/heads/feature $readme refs/heads/feature $base"
[ "$rc" = 0 ] && [ -z "$(runs)" ] || fail "push docs and README.md only: no suite (rc $rc, $(runs))"

# push of a branch without stamp: only the tests of its change against
# <remote>/main (merge base .. branch), only the build where none is known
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
[ "$rc" = 1 ] && [ -z "$(runs)" ] || fail "push without <remote>/main: refused (rc $rc, $(runs))"
other="$(git commit-tree -p "$base" -m same "$(git rev-parse HEAD^{tree})")"
hook pre-push "refs/heads/other $other refs/heads/other $zero" origin
[ "$rc" = 1 ] && [ -z "$(runs)" ] || fail "pushed commit is not HEAD: refused (rc $rc, $(runs))"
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
[ "$(runs)" = "tests=health,alpha skip_ml=" ] && grep -q "no tests for dawd/source/A.cpp" "$tmp/out" ||
    fail "push with a central file: the tests of the other files, with a note, got: $(runs)"
git checkout -q -b central main
echo c > dawd/source/A.cpp; git commit -q --no-verify -am central
hook pre-push "refs/heads/central $(git rev-parse HEAD) refs/heads/central $zero" origin
[ "$rc" = 0 ] && [ "$(runs)" = "tests=none skip_ml=" ] || fail "push of only a central file: only the build (rc $rc, $(runs))"
# the selector fails: no push, nobody knows the tests
mv tools/affected_tests.py "$tmp/at.py"; echo 'raise SystemExit(3)' > tools/affected_tests.py
git commit -q --no-verify -am broken
hook pre-push "refs/heads/central $(git rev-parse HEAD) refs/heads/central $zero" origin
[ "$rc" = 1 ] && [ -z "$(runs)" ] || fail "push with a failing selector: refused (rc $rc, $(runs))"
git checkout -q -b ml main
echo s > dawd/source/ops/Stems.cpp; git add -A; git commit -q --no-verify -m ml
hook pre-push "refs/heads/ml $(git rev-parse HEAD) refs/heads/ml $zero" origin
[ "$(runs)" = "tests=health,beta,ml skip_ml=" ] || fail "push with ML code: ml, got: $(runs)"
# a green selection counts for the same state
# (docs/decisions/2026-12-24-green-selection-counts-for-the-same-state.md)
gstamp="$(git rev-parse --git-path unidaw-suite-green)"
rm -f "$gstamp"
again () { hook pre-push "refs/heads/again $(git rev-parse HEAD) refs/heads/again $zero" origin; }
skipped () { [ "$rc" = 0 ] && [ -z "$(runs)" ] && grep -q "schon grün" "$tmp/out"; }
git checkout -q -b again main
sed -i 's/return 1;/return 3;/' dawd/source/ops/Alpha.cpp; git add -A
STUB_RC=1 STUB_STAMP=1 hook pre-commit
STUB_STAMP=1 hook pre-commit
[ "$rc" = 0 ] && [ "$(runs)" = "tests=health,treeSeed_fields,alpha skip_ml=" ] || fail "commit after a red run: its tests (rc $rc, $(runs))"
hook pre-commit
skipped || fail "second commit of the same green state: no suite (rc $rc, $(runs))"
UNIDAW_COMMIT_TESTS=gamma hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,alpha,gamma skip_ml=" ] || fail "a test more than the green ones: suite, got: $(runs)"
git commit -q --no-verify -m again
again
skipped || fail "push after the green commit: no suite (rc $rc, $(runs))"
rm -f "$gstamp"
STUB_RC=1 STUB_STAMP=1 again
[ "$rc" = 1 ] || fail "red push goes through"
STUB_STAMP=1 again
[ "$rc" = 0 ] && [ "$(runs)" = "tests=health,alpha skip_ml=" ] || fail "push after a red one: its tests (rc $rc, $(runs))"
again
skipped || fail "second push of the same green state: no suite (rc $rc, $(runs))"
# main brings only files without a test run
git checkout -q main; (d=todos; mkdir -p "$d"; echo t > "$d/t.md"); git add -A; git commit -q --no-verify -m todo
git update-ref refs/remotes/origin/main HEAD
git checkout -q again; git merge -q --no-edit main
again
skipped || fail "push after merging only todos: no suite (rc $rc, $(runs))"
echo c > recipes/README.md; git commit -q --no-verify -am recipe
again
[ "$(runs)" = "tests=health,alpha skip_ml=" ] || fail "push after a change of a file unidaw reads: suite, got: $(runs)"
git reset -q --hard HEAD^
# playwright arrives after the green run: its browser checks were skipped
echo node_modules > .git/info/exclude; mkdir -p tests/node_modules/playwright
again
[ "$(runs)" = "tests=health,alpha skip_ml=" ] || fail "green run without playwright, now it is there: suite, got: $(runs)"
rm -r tests/node_modules
# a change of code starts the tests again; green runs add up
sed -i 's/return 3;/return 4;/' dawd/source/ops/Alpha.cpp; git commit -q --no-verify -am code
again
[ "$rc" = 0 ] && [ "$(runs)" = "tests=health,alpha skip_ml=" ] || fail "push after a change of code: suite (rc $rc, $(runs))"
UNIDAW_TESTS=health STUB_STAMP=1 bash tests/run.sh
again
[ "$(runs)" = "tests=health,alpha skip_ml=" ] || fail "only a part green: suite, got: $(runs)"
UNIDAW_TESTS=alpha STUB_STAMP=1 bash tests/run.sh
again
skipped || fail "all tests green in two runs: no suite (rc $rc, $(runs))"
# main: the ML tests run as before, whatever was green
UNIDAW_TESTS=full bash tests/run.sh
hook pre-push "refs/heads/again $(git rev-parse HEAD) refs/heads/main $(git rev-parse main)" origin
[ "$(runs)" = "tests=health,treeSeed_fields,ml skip_ml=" ] || fail "push to main after a green run: ML tests, got: $(runs)"
# only the build
echo c5 > dawd/source/A.cpp; git commit -q --no-verify -am central
git update-ref refs/remotes/origin/main HEAD^
STUB_STAMP=1 again
[ "$(runs)" = "tests=none skip_ml=" ] || fail "central file: only the build, got: $(runs)"
again
skipped || fail "second push, only the build: no suite (rc $rc, $(runs))"
# a note of an older version (only the tree) does not count
git rev-parse 'HEAD^{tree}' > "$gstamp"
again
[ "$(runs)" = "tests=none skip_ml=" ] || fail "note of an older version: suite, got: $(runs)"
rm -f "$gstamp"
git checkout -q main; git reset -q --hard HEAD^
git update-ref refs/remotes/origin/main HEAD
git checkout -q -b nontest main
echo x > tools/x.txt; git add -A; git commit -q --no-verify -m x
hook pre-push "refs/heads/nontest $(git rev-parse HEAD) refs/heads/nontest $zero" origin
[ "$rc" = 0 ] && [ "$(runs)" = "tests=none skip_ml=" ] || fail "push of a file without tests: only the build (rc $rc, $(runs))"
# the change of the working tree (affected_tests.py --work):
# committed, uncommitted and untracked files, a central file adds none
work () { python3 tools/affected_tests.py --work origin/main 2>/dev/null; }
[ -z "$(work)" ] || fail "--work, committed file without tests: $(work)"
echo n > dawd/source/A.cpp
sed -i 's/return 1;/return 2;/' dawd/source/ops/Alpha.cpp
[ "$(work)" = health,alpha ] || fail "--work, uncommitted change: $(work)"
echo n > dawd/source/ops/Stems.cpp
git checkout -q -- dawd/source/ops/Alpha.cpp
[ "$(work)" = health,beta ] || fail "--work, untracked file: $(work)"
rm dawd/source/ops/Stems.cpp; git checkout -q -- .

# --- main merged into a branch that was green before ---------------------
# (docs/decisions/2026-12-25-tests-after-merging-main.md)
# own mapping: One.cpp -> alpha,beta,gamma; Two.cpp -> beta; Three.cpp -> all
git checkout -q -b mbase main
cat >> tests/run_tests.py <<'EOF'


@t("gamma")
def _():
    a = 1


@t("delta")
def _():
    a = 1


@t("guides_all_flow")
def _():
    a = 1
EOF
cat > tests/test_map.txt <<'EOF'
tests/run_tests.py            touched
dawd/source/One.cpp           alpha beta gamma
dawd/source/Two.cpp           beta
dawd/source/Three.cpp         alpha beta gamma delta
tools/x.txt                   none
docs/**                       none
dawd/guides/*.json            guide
dawd/source/Ui.cpp            guides_all_flow
README.md                     delta
**                            full
EOF
for n in One Two Three; do seq 9 > "dawd/source/$n.cpp"; done
echo x > tools/x.txt; git add -A; git commit -q --no-verify -m mbase
mbase="$(git rev-parse HEAD)"
rm -f "$gstamp"
# what tests/run.sh takes without UNIDAW_TESTS
work () { python3 tools/hooks/merge_tests.py origin/main "$(python3 tools/hooks/push_tests.py origin/main 2>/dev/null)" 2>/dev/null | head -1; }
start () {   # start <green|untested>: branch "m" changes One.cpp, origin/main is at the base
    git reset -q --hard; git checkout -q -B m "$mbase"; git update-ref refs/remotes/origin/main "$mbase"
    rm -f "$gstamp"
    sed -i 's/^2$/branch/' dawd/source/One.cpp; git commit -q --no-verify -am branch
    [ "$1" != green ] || { STUB_STAMP=1 pushm; [ "$(runs)" = "tests=health,alpha,beta,gamma skip_ml=" ] || fail "merge: tests of the branch, got: $(runs)"; }
}
upstream () {   # upstream <file> <line> <text>: main changes one line
    git checkout -q --detach origin/main; sed -i "s/^$2\$/$3/" "$1"; git add -A; git commit -q --no-verify -m upstream
    git update-ref refs/remotes/origin/main HEAD; git checkout -q m
}
pushm () { hook pre-push "refs/heads/m $(git rev-parse HEAD) refs/heads/m $zero" origin; }
# green before: only the tests of what main brought
start green; upstream dawd/source/Two.cpp 5 main
git merge -q --no-edit origin/main
[ "$(work)" = beta,health ] || fail "merge, working tree: tests of the new code, got: $(work)"
STUB_RC=1 STUB_STAMP=1 pushm
[ "$rc" = 1 ] || fail "merge: a red test does not block the push"
STUB_STAMP=1 pushm
[ "$rc" = 0 ] && [ "$(runs)" = "tests=beta,health skip_ml=" ] || fail "push after merging main into a green state, got: $(runs)"
pushm
skipped || fail "merge: second push of the same green state (rc $rc, $(runs))"
# main is merged once more: the green merge covers all tests of the branch
upstream dawd/source/Two.cpp 7 again
git merge -q --no-edit origin/main
pushm
[ "$(runs)" = "tests=beta,health skip_ml=" ] || fail "second merge of main, got: $(runs)"
# a test of the branch that was not green before runs too
start untested; UNIDAW_TESTS=health,alpha STUB_STAMP=1 bash tests/run.sh
upstream tools/x.txt x y; git merge -q --no-edit origin/main 2>/dev/null
upstream dawd/source/Two.cpp 5 main; git merge -q --no-edit origin/main
[ "$(work)" = beta,gamma,health ] || fail "merge, partly green before, got: $(work)"
# not green before: the whole selection
start untested; upstream dawd/source/Two.cpp 5 main
git merge -q --no-edit origin/main
[ "$(work)" = health,alpha,beta,gamma ] || fail "merge, not green before, working tree, got: $(work)"
pushm
[ "$(runs)" = "tests=health,alpha,beta,gamma skip_ml=" ] || fail "merge, not green before, got: $(runs)"
# main brings more tests than the branch has: those of the branch
start green; upstream dawd/source/Three.cpp 5 main
git merge -q --no-edit origin/main
pushm
[ "$(runs)" = "tests=health,alpha,beta,gamma skip_ml=" ] || fail "merge with a larger change of main, got: $(runs)"
# only files without a test run: nothing runs
start green; upstream README.md '.*' main
echo note > docs/m.md; git add -A; git commit -q --no-verify -m note
git merge -q --no-edit origin/main
[ -z "$(work)" ] || fail "merge that brings only docs, working tree, got: $(work)"
pushm
skipped || fail "merge that brings only docs: no suite (rc $rc, $(runs))"
# a conflict solved by hand: One.cpp counts as new, in the commit and the push
start green; upstream dawd/source/One.cpp 2 main
upstream dawd/source/Three.cpp 5 main
git merge -q --no-edit origin/main > /dev/null && fail "merge: expected a conflict"
git checkout -q --ours dawd/source/One.cpp; sed -i 's/^branch$/by hand/' dawd/source/One.cpp; git add -A
[ "$(work)" = health,alpha,beta,gamma ] || fail "conflict, working tree, got: $(work)"
hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,alpha,beta,gamma skip_ml=" ] ||
    fail "conflict solved by hand, commit: its tests, not delta of Three.cpp from main, got: $(runs)"
UNIDAW_COMMIT_TESTS=extra hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,alpha,beta,gamma,extra skip_ml=" ] || fail "conflict + UNIDAW_COMMIT_TESTS, got: $(runs)"
STUB_STAMP=1 hook pre-commit
git commit -q --no-verify -m merged
pushm
skipped || fail "push after the green merge commit (rc $rc, $(runs))"
# conflict only in docs, code from main: the commit only builds, the push has the tests of that code
start green; upstream dawd/source/Two.cpp 5 main
echo mine > docs/x.md; git commit -q --no-verify -am mine
upstream docs/x.md '.*' theirs
git merge -q --no-edit origin/main > /dev/null && fail "merge: expected a conflict in docs"
echo both > docs/x.md; git add -A
hook pre-commit
[ "$(runs)" = "tests=none skip_ml=" ] || fail "conflict in docs, commit, got: $(runs)"
git commit -q --no-verify -m merged
pushm
[ "$(runs)" = "tests=beta,health skip_ml=" ] || fail "conflict in docs, push, got: $(runs)"
# hand-changed code in that merge or after it adds its tests
sed -i 's/^9$/later/' dawd/source/Three.cpp; git commit -q --no-verify -am later
pushm
[ "$(runs)" = "tests=health,alpha,beta,gamma,delta skip_ml=" ] || fail "code changed after the merge, got: $(runs)"
# a central file from main selects no tests, one changed by hand after the
# merge brings back the whole selection
start green; upstream dawd/source/A.cpp '.*' main
git merge -q --no-edit origin/main
pushm
[ "$(runs)" = "tests=none skip_ml=" ] || fail "merge that brings a central file, got: $(runs)"
echo hand > dawd/source/A.cpp; git commit -q --no-verify -am hand
pushm
[ "$(runs)" = "tests=health,alpha,beta,gamma skip_ml=" ] || fail "central file changed by hand after the merge, got: $(runs)"
# a part of a test (guides_all_flow:<guide>): green for this guide only; the
# whole test covers it
start green; mkdir -p dawd/guides; echo 1 > dawd/guides/own.json; git add -A; git commit -q --no-verify -m guide
STUB_STAMP=1 pushm
[ "$(runs)" = "tests=health,alpha,beta,gamma,guides_all_flow:own skip_ml=" ] || fail "new guide, got: $(runs)"
tree="$(bash tools/suite_stamp.sh tree)"
bash tools/suite_stamp.sh check "$tree" guides_all_flow:own || fail "stamp: the guide that was walked"
! bash tools/suite_stamp.sh check "$tree" guides_all_flow || fail "stamp: one guide counts as all"
! bash tools/suite_stamp.sh check "$tree" guides_all_flow:other || fail "stamp: one guide counts as another"
git checkout -q --detach origin/main; mkdir -p dawd/guides; echo 1 > dawd/guides/other.json; git add -A
git commit -q --no-verify -m upstream; git update-ref refs/remotes/origin/main HEAD; git checkout -q m
git merge -q --no-edit origin/main
STUB_STAMP=1 pushm
[ "$(runs)" = "tests=health skip_ml=" ] || fail "merge that brings a guide: not a test of the branch, got: $(runs)"
bash tools/suite_stamp.sh mark "$(bash tools/suite_stamp.sh tree)" guides_all_flow
bash tools/suite_stamp.sh check "$(bash tools/suite_stamp.sh tree)" guides_all_flow:third || fail "stamp: all guides cover each one"
# --- only the missing tests run, green ones stay green over merges of main ---
# (docs/decisions/2026-12-27-hooks-run-only-the-missing-tests.md)
green () { bash tools/suite_stamp.sh check "$(git write-tree)" "$1"; }   # green for the staged state?
mergec () { git merge -q --no-commit --no-ff origin/main > /dev/null 2>&1 || true; }   # a merge, not committed yet
# push: one test missing
start untested; UNIDAW_TESTS=health,alpha,beta STUB_STAMP=1 bash tests/run.sh
STUB_RC=1 STUB_STAMP=1 pushm
[ "$rc" = 1 ] && [ "$(runs)" = "tests=health,gamma skip_ml=" ] || fail "push, one test missing: only this one (rc $rc, $(runs))"
STUB_STAMP=1 pushm
[ "$rc" = 0 ] && [ "$(runs)" = "tests=health,gamma skip_ml=" ] || fail "push, the missing test was red: again (rc $rc, $(runs))"
pushm
skipped || fail "push, the missing test is green now: no suite (rc $rc, $(runs))"
# commit: a part missing; a name the mapping does not know: the whole selection
start untested; sed -i 's/^3$/more/' dawd/source/One.cpp; git add -A
UNIDAW_TESTS=health,treeSeed_fields,alpha STUB_STAMP=1 bash tests/run.sh
hook pre-commit
[ "$(runs)" = "tests=health,beta,gamma skip_ml=" ] || fail "commit, two tests missing, got: $(runs)"
UNIDAW_COMMIT_TESTS=ml hook pre-commit
[ "$(runs)" = "tests=health,beta,gamma,ml skip_ml=" ] || fail "commit, ML tests missing too, got: $(runs)"
UNIDAW_COMMIT_TESTS=unknown hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,alpha,beta,gamma,unknown skip_ml=" ] || fail "commit, unknown test, got: $(runs)"
# two merges of main, the selection never gets smaller (gamma was never green):
# alpha stays green, gamma does not become green; main touches beta, so it waits
# for the push, which runs beta and gamma
start untested; UNIDAW_TESTS=health,alpha,beta STUB_STAMP=1 bash tests/run.sh
for line in 5 7; do
    upstream dawd/source/Two.cpp $line main; mergec
    STUB_STAMP=1 hook pre-commit
    [ "$rc" = 0 ] && [ "$(runs)" = "tests=none skip_ml=" ] || fail "merge commit, line $line (rc $rc, $(runs))"
    green alpha || fail "merge commit, line $line: a test of the branch is no longer green"
    ! green beta || fail "merge commit, line $line: main touched beta and it did not run"
    ! green gamma || fail "merge commit, line $line: a test that never ran counts as green"
    git commit -q --no-verify -m merged
done
pushm
[ "$(runs)" = "tests=beta,gamma,health skip_ml=" ] || fail "push after two merges: only the missing tests, got: $(runs)"
# the same with every test green before: only what main touched is left
start green
for line in 5 7; do
    upstream dawd/source/Two.cpp $line main; mergec
    STUB_STAMP=1 hook pre-commit; git commit -q --no-verify -m merged
done
pushm
[ "$(runs)" = "tests=beta,health skip_ml=" ] || fail "push after two green merges, got: $(runs)"
# a red merge commit notes nothing
start green; upstream dawd/source/Two.cpp 5 main; mergec
STUB_RC=1 STUB_STAMP=1 hook pre-commit
[ "$rc" = 1 ] && ! green alpha || fail "red merge commit keeps tests green (rc $rc)"
# the selection was already run by hand: no suite, and the branch stays green
UNIDAW_TESTS=health,treeSeed_fields,beta STUB_STAMP=1 bash tests/run.sh
hook pre-commit
skipped && green alpha,gamma || fail "merge commit, tests green by hand: the branch is no longer green (rc $rc, $(runs))"
git commit -q --no-verify -m merged
# an unstaged change: the run notes the working tree, nothing is kept for it
start green; upstream dawd/source/Two.cpp 5 main; mergec
sed -i 's/^7$/unstaged/' dawd/source/One.cpp
STUB_STAMP=1 hook pre-commit
tree="$(bash tools/suite_stamp.sh tree)"
bash tools/suite_stamp.sh check "$tree" none && ! bash tools/suite_stamp.sh check "$tree" alpha ||
    fail "merge commit with an unstaged change: alpha must not be green for the working tree"
git add -A; git commit -q --no-verify -m merged
# main brought code whose test did not run: this test is not kept
start green; upstream dawd/source/Two.cpp 5 main; git merge -q --no-edit origin/main
upstream dawd/source/A.cpp '.*' main; mergec
STUB_STAMP=1 hook pre-commit
[ "$(runs)" = "tests=none skip_ml=" ] && green alpha,gamma && ! green beta || fail "merge after an untested merge: beta must not be green (rc $rc, $(runs))"
git commit -q --no-verify -m merged
# a central file changed by hand in the merge: nothing is kept
start green; upstream dawd/source/Two.cpp 5 main; mergec
echo hand > dawd/source/A.cpp; git add -A
STUB_STAMP=1 hook pre-commit
! green alpha || fail "central file changed by hand in the merge: alpha must not stay green (rc $rc, $(runs))"
git commit -q --no-verify -m merged
# parts of a test
python3 -B - tools/hooks <<'EOF' || fail "still_green: parts of a test"
import sys
sys.path.insert(0, sys.argv[1])
from merge_tests import still_green
g = "guides_all_flow"
assert still_green({g}, {g}, {g + ":a"}, set()) == set()       # guide a changed and was not walked
assert still_green({g}, {g}, {g + ":a"}, {g + ":a"}) == {g}
assert still_green({g + ":a"}, {g + ":a"}, {g + ":b"}, set()) == {g + ":a"}
assert still_green({g + ":a"}, {g}, {g}, set()) == set()
assert still_green({g}, {g + ":a"}, set(), set()) == set()     # one guide is not all
assert still_green({"x", "y"}, {"full"}, {"y"}, set()) == {"x"}
EOF
# another branch merged, not main: the whole selection
start green; git checkout -q --detach "$mbase"; sed -i 's/^5$/other/' dawd/source/Two.cpp; git commit -q --no-verify -am other
other="$(git rev-parse HEAD)"; git checkout -q m; git merge -q --no-edit "$other"
pushm
[ "$(runs)" = "tests=health,alpha,beta,gamma skip_ml=" ] || fail "merge of another branch, got: $(runs)"
# --- the stages: a commit runs a few tests, the push more of the selection ---
# (docs/decisions/2026-12-27-small-commit-selection-before-pull-request.md)
# opWide: 7 tests name it, one is about it
git reset -q --hard; git checkout -q -B stages "$base"
for n in other1 other2 other3 other4 other5 other6 op_wide_flow; do
    printf '\n\n@t("%s")\ndef _():\n    api("opWide")\n' $n
done >> tests/run_tests.py
echo '    { "opWide", "test", false, opWide },' >> dawd/source/OpRegistry.cpp
sed -i '$d' dawd/source/ops/Alpha.cpp
printf '\n    juce::var opWide (Ctx& ctx)\n    {\n        return 5;\n    }\n}\n' >> dawd/source/ops/Alpha.cpp
git add -A; git commit -q --no-verify -m stages; git update-ref refs/remotes/origin/main HEAD
rm -f "$gstamp"
sed -i 's/return 5;/return 6;/' dawd/source/ops/Alpha.cpp; git add -A
STUB_STAMP=1 hook pre-commit
[ "$(runs)" = "tests=health,treeSeed_fields,op_wide_flow skip_ml=" ] || fail "stages, commit: only the test about the op, got: $(runs)"
git commit -q --no-verify -m wide
pushs () { hook pre-push "refs/heads/stages $(git rev-parse HEAD) refs/heads/stages $zero" origin; }
STUB_RC=1 pushs
[ "$rc" = 1 ] && [ "$(runs)" = "tests=health,other1,other2,other3,other4,other5,other6 skip_ml=" ] ||
    fail "stages, push: the rest of the selection, red blocks (rc $rc, $(runs))"
STUB_STAMP=1 pushs
[ "$rc" = 0 ] || fail "stages, push: green (rc $rc)"
pushs
skipped || fail "stages, second push of the same state (rc $rc, $(runs))"
# --- the push of a large change: direct tests and at most 30 random ones ---
# (docs/decisions/2026-12-29-push-runs-direct-and-random-tests.md)
# Many.cpp: own_flow directly; 40 tests, all guides, an ML test and one that
# needs all tests before it only by a word that more than 5 tests name
git reset -q --hard; git checkout -q -B many "$base"
{
    printf '\n\nML_TESTS = ("slow_ml",)\nCHAIN_TESTS = ("chained",)\n'
    printf '\n\n@t("own_flow")\ndef _():\n    a = 1\n'
    for n in $(seq -f 'm%g' 40) guides_all_flow slow_ml chained; do
        printf '\n\n@t("%s")\ndef _():\n    api("manyword")\n' "$n"
    done
} >> tests/run_tests.py
{ echo 'dawd/source/Many.cpp          own_flow names:manyword'; cat tests/test_map.txt; } > "$tmp/map"
cp "$tmp/map" tests/test_map.txt
seq 9 > dawd/source/Many.cpp; seq 9 > dawd/source/Two.cpp
sed -i '1i dawd/source/Two.cpp           m1 m2 m3' tests/test_map.txt
git add -A; git commit -q --no-verify -m many; git update-ref refs/remotes/origin/main HEAD
rm -f "$gstamp"
sed -i 's/^2$/branch/' dawd/source/Many.cpp; git commit -q --no-verify -am many-change
pushl () { hook pre-push "refs/heads/many $(git rev-parse HEAD) refs/heads/many $zero" origin; }
chosen () { runs | sed 's/^tests=//; s/ .*//' | tr ',' '\n'; }
randoms () { chosen | grep -cE '^m[0-9]+$' || true; }
pushl
first="$(runs)"
chosen | grep -qx own_flow || fail "large push: the direct test is missing, got: $first"
[ "$(randoms)" = 30 ] && [ "$(chosen | wc -l)" = 32 ] || fail "large push: health, own_flow and 30 random tests, got: $first"
! chosen | grep -qE 'guides_all_flow|slow_ml|chained' || fail "large push: slow or chained tests are not random, got: $first"
grep -q "2 direct tests, 30 random ones; 13 more affected tests do not run" "$tmp/out" || fail "large push: numbers: $(cat "$tmp/out")"
STUB_RC=1 STUB_STAMP=1 pushl
[ "$rc" = 1 ] && [ "$(runs)" = "$first" ] || fail "large push: the same state, the same tests, red blocks (rc $rc, $(runs))"
echo note > docs/many.md; git add -A; git commit -q --no-verify -m note
STUB_STAMP=1 pushl
[ "$rc" = 0 ] && [ "$(runs)" = "$first" ] || fail "large push: a change of docs keeps the choice (rc $rc, $(runs))"
tree="$(git rev-parse 'HEAD^{tree}')"
for t in $(seq -f 'm%g' 40); do
    ran=0; case ",${first#tests=}," in *",$t,"*|*",$t "*) ran=1 ;; esac
    noted=0; bash tools/suite_stamp.sh check "$tree" "$t" && noted=1
    [ "$ran" = "$noted" ] || fail "large push: $t ran=$ran, noted as green=$noted"
done
pushl
skipped || fail "large push: second push of the green state (rc $rc, $(runs))"
# main touches three tests: a new state, a new choice, but what was green and
# is not touched does not run again
before="$first"
git checkout -q --detach origin/main; sed -i 's/^5$/main/' dawd/source/Two.cpp; git commit -q --no-verify -am upstream
git update-ref refs/remotes/origin/main HEAD; git checkout -q many; git merge -q --no-edit origin/main
STUB_STAMP=1 pushl
[ "$rc" = 0 ] && [ "$(randoms)" -le 13 ] || fail "large push after a merge of main: at most the 10 not run and the 3 touched (rc $rc, $(runs))"
for t in $(chosen); do
    case "$t" in health|m1|m2|m3) continue ;; esac
    case ",${before#tests=}" in *",$t,"*|*",$t "*) fail "large push after a merge: $t was green and runs again" ;; esac
done
pushl
skipped || fail "large push after a merge: second push (rc $rc, $(runs))"
sed -i 's/^3$/more/' dawd/source/Many.cpp; git commit -q --no-verify -am more
pushl
[ "$(randoms)" = 30 ] && [ "$(runs)" != "$first" ] || fail "large push: another state, another choice, got: $(runs)"
# a run by hand chooses like the push of the same state, before the commit too:
# a changed file, a new one git does not track yet, an open merge of main
# (docs/decisions/2026-12-29-runs-by-hand-choose-like-the-push.md)
rm -f "$gstamp"
byhand () { python3 tools/hooks/push_tests.py origin/main 2> "$tmp/out"; }
like_push () {   # like_push <what>: $hand is the choice before the commit
    pushl
    [ -n "$hand" ] && [ "$(runs)" = "tests=$hand skip_ml=" ] || fail "by hand, $1: not the choice of the push: $hand / $(runs)"
}
sed -i 's/^4$/by hand/' dawd/source/Many.cpp
hand="$(byhand)"
[ "$(tr ',' '\n' <<< "$hand" | grep -cE '^m[0-9]+$')" = 30 ] && grep -q "2 direct tests, 30 random ones; 13 more affected tests do not run" "$tmp/out" ||
    fail "by hand, uncommitted: direct tests and 30 random ones, got: $hand, $(cat "$tmp/out")"
[ "$(byhand)" = "$hand" ] || fail "by hand: the same state, another choice"
git commit -q --no-verify -am byhand
like_push "uncommitted change"
# opAlpha only in the lines of the new file: they count before git tracks it
sed -i '1i dawd/source/ops/New.cpp        code' tests/test_map.txt
sed 's/opAlpha/opNew/' dawd/source/ops/Alpha.cpp > dawd/source/ops/New.cpp
echo '    { "opNew", "test", false, opNew },' >> dawd/source/OpRegistry.cpp
printf '\n\n@t("new_flow")\ndef _():\n    api("opNew")\n' >> tests/run_tests.py
hand="$(byhand)"
case ",$hand," in *,new_flow,*) ;; *) fail "by hand, untracked file: its test is missing, got: $hand" ;; esac
git add -A; git commit -q --no-verify -m new
like_push "untracked file"
git checkout -q --detach origin/main; sed -i 's/^7$/main/' dawd/source/Two.cpp; git commit -q --no-verify -am upstream
git update-ref refs/remotes/origin/main HEAD; git checkout -q many
git merge -q --no-commit --no-ff origin/main > /dev/null 2>&1
hand="$(byhand)"
git commit -q --no-verify -m merged
like_push "open merge of main"
git update-ref refs/remotes/origin/main "$mbase"
rm -f "$gstamp"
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
[ "$(runs)" = "tests=none skip_ml=" ] || fail "stub runs tools/hooks/pre-commit, got: $(runs)"
mkdir "$tmp/old"; git -C "$tmp/old" init -q
[ "$(cd "$tmp/old" && bash "$hooks/pre-commit")" = legacy-hook ] || fail "checkout without tools/hooks: legacy hook"
# several worktrees set up at once share the hooks folder: every run ends with
# exit 0, the stubs are right, the old hook is kept, no .new file stays
cp "$hooks/pre-commit" "$tmp/stub-commit"; cp "$hooks/pre-push" "$tmp/stub-push"
for round in 1 2 3 4 5; do
    rm -f "$hooks/pre-push" "$hooks/pre-commit.legacy"
    printf '#!/bin/sh\necho legacy-hook\n' > "$hooks/pre-commit"
    pids=()
    for i in 1 2 3 4 5 6 7 8; do
        bash tools/install_hooks.sh > "$tmp/install-$i" 2>&1 & pids+=($!)
    done
    red=0
    for p in "${pids[@]}"; do wait "$p" || red=$((red + 1)); done
    [ "$red" = 0 ] || fail "install at once, round $round: $red of 8 runs failed: $(cat "$tmp"/install-? | grep -v '^install_hooks:' | head -n 1)"
    cmp -s "$hooks/pre-commit" "$tmp/stub-commit" && cmp -s "$hooks/pre-push" "$tmp/stub-push" &&
        [ -x "$hooks/pre-commit" ] && [ -x "$hooks/pre-push" ] || fail "install at once, round $round: wrong stubs"
    grep -q legacy-hook "$hooks/pre-commit.legacy" || fail "install at once, round $round: old hook lost"
    [ ! -e "$hooks/pre-commit.new" ] && [ ! -e "$hooks/pre-push.new" ] || fail "install at once, round $round: .new file left"
done

# --- the stamp of the real tests/run.sh (no build, run_tests.py stubbed) ---
f="$tmp/full"
mkdir -p "$f/tests" "$f/tools" "$f/dawd/patches" "$f/bin"
cp "$here/tests/run.sh" "$here/tests/clean_runs.py" "$f/tests/"
cp "$here/tools/suite_stamp.sh" "$f/tools/"
for s in tests/check_patches.sh tests/check_run_abort.sh tests/check_hooks.sh tests/check_browser.sh dawd/patches/apply.sh; do
    echo 'exit 0' > "$f/$s"
done
echo 'exit 0' > "$f/tests/check_rerun.sh"
printf 'import sys\nsys.exit(0)\n' > "$f/tests/check_literals.py"
cp "$f/tests/check_literals.py" "$f/tests/ports_free.py"
printf '#!/bin/sh\nexit 0\n' > "$f/bin/cmake"; chmod +x "$f/bin/cmake"
cat > "$f/tests/run_tests.py" <<'EOF'
import os, sys
rc = int(os.environ.get("STUB_RC", "0")) if os.environ.get("UNIDAW_GROUP") == "B" else 0
print("1/1 tests ok", flush=True)
open("asked", "a").write(os.environ.get("UNIDAW_TESTS", "") + "\n")
open(os.environ["UNIDAW_SUITE_RESULTS"], "a").write(f"{1 - rc} 1\n")
sys.exit(rc)
EOF
echo /asked > "$f/.gitignore"
printf '#!/usr/bin/env python3\nprint(1)\n' > "$f/tools/affected_tests.py"   # --groups: one instance
mkdir "$f/tools/hooks"
printf 'import os, sys\nassert sys.argv[1:] == ["origin/main"]\nprint(os.environ.get("STUB_CHOICE", ""))\nprint("push_tests: 1 direct tests", file=sys.stderr)\n' > "$f/tools/hooks/push_tests.py"
printf 'import sys\nprint(sys.argv[2])\nprint()\n' > "$f/tools/hooks/merge_tests.py"
git -C "$f" init -q -b main
git -C "$f" add -A; git -C "$f" commit -q --no-verify -m base
fstamp="$f/.git/unidaw-suite-green"
flog="$tmp/suite-runs.jsonl"
full () { (cd "$f" && rm -f asked && UNIDAW_TESTS="${UNIDAW_TESTS-full}" TMPDIR="$tmp" UNIDAW_SUITE_LOG="$flog" PATH="$f/bin:$PATH" UNIDAW_HEAVY_LOCK="$tmp/heavy.lock" UNIDAW_PORT_LOCK_DIR="$tmp" bash tests/run.sh) > "$tmp/out" 2>&1; }
echo x > "$f/untracked.txt"
full || fail "run.sh with stubs: exit $?"
[ "$(cat "$fstamp" 2>/dev/null)" = "$(bash "$f/tools/suite_stamp.sh" tree) no-browser full" ] || fail "run.sh: green full run stamps the working tree"
grep -q "Noted as green for this state" "$tmp/out" || fail "run.sh: no line about the stamp"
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
# without UNIDAW_TESTS: the choice of the push (push_tests.py), never the full suite; none known
# (also no origin/main) = the build, run_tests.py does not start
asked () { cat "$f/asked" 2>/dev/null | tr '\n' ' '; }
UNIDAW_TESTS= STUB_CHOICE=alpha full && [ -z "$(asked)" ] || fail "run.sh without origin/main: only the build, asked: $(asked)"
git -C "$f" update-ref refs/remotes/origin/main HEAD
UNIDAW_TESTS= STUB_CHOICE=alpha,beta full && [ "$(asked)" = "alpha,beta " ] && grep -q "1 direct tests" "$tmp/out" || fail "run.sh: the direct and random tests, with their numbers, asked: $(asked)"
UNIDAW_TESTS= full && [ -z "$(asked)" ] && grep -q "Build ok, no tests run" "$tmp/out" || fail "run.sh, none affected: only the build, asked: $(asked)"
# a green selection notes its tests; not with a switch that leaves out a part
ftree="$(bash "$f/tools/suite_stamp.sh" tree)"
[ "$(grep "^$ftree " "$fstamp" | cut -d' ' -f3 | sort -u | tr '\n' ' ')" = "alpha,beta health none " ] ||
    fail "run.sh: notes of the green selections: $(cat "$fstamp")"
# the smaller selection after a merge of main, and the tests it covers
printf 'print("beta")\nprint("alpha,beta")\n' > "$f/tools/hooks/merge_tests.py"
rm -f "$fstamp"
UNIDAW_TESTS= STUB_CHOICE=alpha,beta flog="$tmp/merge.jsonl" full && [ "$(asked)" = "beta " ] &&
    [ "$(cut -d' ' -f3 "$fstamp")" = beta,alpha,beta ] || fail "run.sh after a merge: asked $(asked), noted $(cat "$fstamp")"
rm "$fstamp"
UNIDAW_GUIDES=x UNIDAW_TESTS=health flog="$tmp/guides.jsonl" full && [ ! -e "$fstamp" ] || fail "run.sh: UNIDAW_GUIDES must not stamp"
# tests/run_tests.py on its own runs nothing without a selection
grep -q 'no tests selected' "$here/tests/run_tests.py" || fail "run_tests.py: no guard for an empty UNIDAW_TESTS"
# no script but the nightly run asks for the full suite
asks="$(cd "$here" && grep -rlE '^[^#]*UNIDAW_TESTS=\\?"?full' tools tests/*.sh dawd/launcher | grep -vE '^(tools/nightly(_check)?\.sh|tests/check_(hooks|rerun|run_abort)\.sh)$' || true)"
[ -z "$asks" ] || fail "scripts that start the full suite: $asks"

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
    ("manual", "none", False, 0, 0, "green"),
    ("manual", "alpha,beta", False, 1, 0, "green"),
    ("manual", "none", False, 0, 0, "green"),
]
got = [(r["reason"], r["selection"], r["skipMl"], r["tests"], r["failed"], r["result"]) for r in runs]
assert got == want, f"run log:\n{got}\nwant:\n{want}"
total = next(int(l.split()[1]) for l in open("/proc/meminfo") if l.startswith("MemTotal:")) / 1024 / 1024
for r in runs:
    assert 0 < r["minFreeGb"] <= total, r   # also in a red run
    assert r["branch"] == "main" and isinstance(r["seconds"], int) and r["time"][:2] == "20", r
    assert r["waitHeavy"] == r["waitMidi"] == r["waitMemory"] == 0 and 0 <= r["cpuSeconds"] < 60, r
assert sum(r["cpuSeconds"] for r in runs) > 0, "no CPU time in any run"   # a run that stops at once rounds to 0.0
EOF
# all runs on one day, also when midnight fell between them
today="$(date +%F)"
sed -i -E "s/\"time\": \"[0-9-]{10}/\"time\": \"$today/" "$flog"
python3 "$here/tools/suite_runs.py" --log "$flog" > "$tmp/summary" || fail "suite_runs.py: exit $?"
grep -qE "^$today +manual +9 +4 +3 +0 " "$tmp/summary" && grep -qE "^$today +pre-push +1 +0 +0 +0 " "$tmp/summary" &&
    grep -qE "^total +all +10 +4 +3 +0 " "$tmp/summary" || { fail "suite_runs.py: runs per day and reason"; cat "$tmp/summary"; }
[ "$(python3 "$here/tools/suite_runs.py" --log "$tmp/none.jsonl")" = "no run log yet: $tmp/none.jsonl" ] || fail "suite_runs.py: missing log"

# --- run log: seconds waited at a lock, CPU time, smallest free RAM ---------
# Nothing here may depend on how long a step takes: the machine can stop this
# whole script for minutes (SIGSTOP) while the clocks go on. So this shell holds
# the heavy lock itself and lets go once run.sh has got as far as it should, and
# the seconds in the run log are compared with the seconds that really passed.
wlog="$tmp/waits.jsonl"
until_true () {   # until_true <command ...>: wait for it while run.sh ($rp) runs; counts tries, not time
    local i
    for i in $(seq 600); do
        "$@" && return
        kill -0 "$rp" 2>/dev/null || break
        sleep 0.1
    done
    "$@" || { fail "run.sh that waits for the heavy lock, not reached: $*"; cat "$tmp/out"; }
}
sampled () { cat "$tmp"/dawd-suite-*/memory 2>/dev/null | grep -qx "$(($1 * 1024))"; }   # run.sh has seen <MB> of free RAM
# flock stub: marks that run.sh now waits for the heavy lock (fd 8)
printf '#!/bin/sh\n[ "$1" != 8 ] || touch "$STUB_WAITING"\nexec "%s" "$@"\n' "$(command -v flock)" > "$f/bin/flock"
chmod +x "$f/bin/flock"
waiting_run () {   # waiting_run <MB> [VAR=value ...]: run.sh (pid in rp) waits at least 2 s for the lock, free RAM <MB>, then 8 GB
    ram "$1"
    rm -f "$tmp/waiting"
    exec 7>"$tmp/heavy.lock"; flock 7
    began=$SECONDS
    (cd "$f" && exec env UNIDAW_TESTS=health TMPDIR="$tmp" UNIDAW_SUITE_LOG="$wlog" PATH="$f/bin:$PATH" UNIDAW_HEAVY_LOCK="$tmp/heavy.lock" \
        UNIDAW_PORT_LOCK_DIR="$tmp" STUB_WAITING="$tmp/waiting" "${@:2}" bash tests/run.sh) > "$tmp/out" 2>&1 7>&- &
    rp=$!
    until_true [ -e "$tmp/waiting" ]
    until_true sampled "$1"
    sleep 2 7>&-
    ram 8192
}
# the waits of the tests come from run_tests.py through UNIDAW_SUITE_WAITS
cat >> "$f/tests/run_tests.py.new" <<'EOF'
import os
if "STUB_WAITS" in os.environ:
    open(os.environ["UNIDAW_SUITE_WAITS"], "a").write(os.environ["STUB_WAITS"])
EOF
cat "$f/tests/run_tests.py" >> "$f/tests/run_tests.py.new"
mv "$f/tests/run_tests.py.new" "$f/tests/run_tests.py"
# free RAM: low while the run waits for the lock, higher at its end
ram () { echo "MemAvailable: $(($1 * 1024)) kB" > "$tmp/meminfo.new" && mv "$tmp/meminfo.new" "$tmp/meminfo"; }
export UNIDAW_MEMINFO="$tmp/meminfo"
waiting_run 1536 STUB_WAITS=$'heavy 60\nmidi 90.5\nmemory 30\n'
exec 7>&-
wait "$rp" || fail "run.sh: run that waits for the heavy lock"
took=$((SECONDS - began + 1))
# aborted while it waits: the seconds up to then count. `timeout` sends SIGTERM
# to run.sh and then to its whole group; the second one can come late and hit
# the process that writes the line. Here run.sh gets only the first one, and
# this python3 gets the late one in exactly that process, every time.
printf '#!/bin/sh\n[ "${2-}" != "$STUB_LATE_TERM" ] || kill -TERM $$\nexec "%s" "$@"\n' "$(command -v python3)" > "$f/bin/python3"
chmod +x "$f/bin/python3"
rm -f "$fstamp"
waiting_run 1024 STUB_LATE_TERM="$wlog"
kill "$rp" 2>/dev/null || true
wait "$rp" && fail "run.sh: ended while the lock is held"
aborted=$((SECONDS - began + 1))
exec 7>&-
unset UNIDAW_MEMINFO
[ ! -e "$fstamp" ] || fail "run.sh: aborted run must not stamp"
python3 - "$wlog" "$took" "$aborted" <<'EOF' || fail "run.sh: waits and free RAM in the run log"
import json, sys
a, b = [json.loads(l) for l in open(sys.argv[1])]
took, aborted = map(int, sys.argv[2:])   # upper limits: how long this script saw the runs
assert a["result"] == "green" and 62 <= a["waitHeavy"] <= 60 + took and a["waitMidi"] == 90.5 and a["waitMemory"] == 30, (a, took)
assert b["result"] == "aborted" and 2 <= b["waitHeavy"] <= aborted and b["waitMidi"] == 0, (b, aborted)
assert a["minFreeGb"] == 1.5 and b["minFreeGb"] == 1.0, (a, b)
EOF
# summary: minutes and smallest free RAM per day; a line without the fields stays readable
cat > "$wlog" <<'EOF'
{"time": "2026-12-23T10:00:00+01:00", "reason": "manual", "selection": "full", "seconds": 600, "result": "green"}
{"time": "2026-12-24T10:00:00+01:00", "reason": "manual", "selection": "x", "seconds": 60, "result": "green"}
{"time": "2026-12-24T11:00:00+01:00", "reason": "manual", "selection": "x", "seconds": 60, "waitHeavy": 90, "waitMidi": 30, "waitMemory": 0, "cpuSeconds": 600, "minFreeGb": 1.96, "result": "green"}
{"time": "2026-12-24T12:00:00+01:00", "reason": "manual", "selection": "x", "seconds": 60, "waitHeavy": 30, "waitMidi": 0, "waitMemory": 0, "cpuSeconds": null, "minFreeGb": 7.5, "result": "green"}
EOF
python3 "$here/tools/suite_runs.py" --days 0 --log "$wlog" > "$tmp/summary" || fail "suite_runs.py with waits: exit $?"
grep -qE "^2026-12-23 +all +1 +1 +0 +0 +10\.0 +- +- +- +- +-$" "$tmp/summary" &&
    grep -qE "^2026-12-24 +all +3 +0 +0 +0 +3\.0 +2\.0 +0\.5 +0\.0 +10\.0 +1\.96$" "$tmp/summary" ||
    { fail "suite_runs.py: waits, CPU time and free RAM per day"; cat "$tmp/summary"; }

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
