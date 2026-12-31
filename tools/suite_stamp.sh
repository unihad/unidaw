#!/usr/bin/env bash
# The last green test runs of this checkout: state and tests. The hooks run
# no test again that was green for the same state
# (docs/decisions/2026-12-24-green-selection-counts-for-the-same-state.md).
#
#   suite_stamp.sh tree                  tree hash of the working tree (tracked
#                                        and untracked files, without ignored ones)
#   suite_stamp.sh mark <tree> <tests>   note <tests> (value of UNIDAW_TESTS:
#                                        full, none or a list) as green for <tree>
#                                        (tests/run.sh after a green run whose
#                                        tree did not change)
#   suite_stamp.sh check <tree> <tests>  exit 0 if all <tests> were green for
#                                        this state, in one run or in several.
#                                        States that differ only in files without
#                                        a test run (tools/hooks/docs_only.sh)
#                                        are the same; full covers every test;
#                                        none (only the build) needs any green run
#   suite_stamp.sh missing <tree> <tests>  print the tests to run: those of <tests>
#                                        that check does not find, with what they
#                                        need before them (affected_tests.py
#                                        --tests); nothing if all were green. The
#                                        hooks run these
#                                        (docs/decisions/2026-12-27-hooks-run-only-the-missing-tests.md)
#   suite_stamp.sh green <tree>          print all tests noted as green for this
#                                        state (comma-separated); exit 1 without a
#                                        green run (tools/hooks/merge_tests.py)
#
# The notes live in the git folder of the checkout (per worktree), not in
# the tree: one line "<tree> <browser|no-browser> <tests>" per run, the last
# 20. Outside a git checkout: tree prints nothing, check fails.
set -e
cd "$(dirname "$0")/.."
stamp="$(git rev-parse --git-path unidaw-suite-green 2>/dev/null)" || exit 1
# without playwright the browser checks of a selection skip and stay green
browser=no-browser
[ -d tests/node_modules/playwright ] && browser=browser
green_tests () {   # green_tests <tree>: sets $green to ",<tests>,<tests>…", empty without a run
    local tree with tests paths
    green=""
    [ -f "$stamp" ] || return 0
    . tools/hooks/docs_only.sh
    while read -r tree with tests; do
        [ -n "$tests" ] || continue   # line of an older version
        # playwright came later: the browser checks have not run yet
        [ "$with" = no-browser ] && [ "$browser" = browser ] && continue
        # fails if git has removed the old tree: counts as another state
        paths="$(git -c core.quotePath=false diff-tree -r --name-only "$tree" "$1" 2>/dev/null)" || continue
        printf '%s\n' "$paths" | docs_only || continue
        green="$green,$tests"
    done < "$stamp"
}
not_green () {   # not_green <tests>: sets $missing to the ones not in $green (",<test>,<test>…")
    local t
    missing=""
    if [ -z "$green" ]; then missing=",$1"; return; fi
    case "$green," in *,full,*) return ;; esac
    [ "$1" = none ] && return
    for t in ${1//,/ }; do   # the whole test covers a part of it (guides_all_flow:<guide>), not the other way round
        case "$green," in *",$t,"*|*",${t%%:*},"*) ;; *) missing="$missing,$t" ;; esac
    done
}
case "$1" in
    tree)
        # copy of the index, so the real one stays untouched; -p keeps its
        # mtime: git hashes an entry again only if the file is not older than
        # the index (whole seconds) — with a newer copy, a change of the same
        # size in the second of the last index write would count as unchanged
        idx="$(mktemp "${TMPDIR:-/tmp}/unidaw-stamp-index-XXXXXX")"
        trap 'rm -f "$idx"' EXIT
        cp -p "$(git rev-parse --git-path index)" "$idx" 2>/dev/null || true
        GIT_INDEX_FILE="$idx" git add -A
        GIT_INDEX_FILE="$idx" git write-tree
        ;;
    mark)
        [ -n "$2" ] && [ -n "$3" ] || exit 1
        { tail -n 19 "$stamp" 2>/dev/null || true; echo "$2 $browser $3"; } > "$stamp.$$"
        mv "$stamp.$$" "$stamp"
        ;;
    check)
        [ -n "$2" ] && [ -n "$3" ] || exit 1
        green_tests "$2"
        not_green "$3"
        [ -z "$missing" ]
        ;;
    missing)
        [ -n "$2" ] && [ -n "$3" ] || exit 1
        green_tests "$2"
        not_green "$3"
        [ -n "$missing" ] || exit 0
        if [ "$missing" = ",$3" ]; then echo "$3"; exit 0; fi
        tests=""
        groups=""   # ml and ui are no tests: affected_tests.py does not know them
        for t in ${missing//,/ }; do
            case "$t" in ml|ui) groups="$groups,$t" ;; *) tests="$tests,$t" ;; esac
        done
        # health: only a group is missing, it still needs the base tests
        tests="${tests:-,health}"
        # an unknown name: the whole selection, tests/run_tests.py deals with it
        if need="$(python3 tools/affected_tests.py --tests "${tests#,}" 2>/dev/null)" && [ -n "$need" ]; then
            echo "$need$groups"
        else
            echo "$3"
        fi
        ;;
    green)
        [ -n "$2" ] || exit 1
        green_tests "$2"
        [ -n "$green" ] || exit 1
        echo "${green#,}"
        ;;
    *)
        echo "usage: $0 tree | mark <tree> <tests> | check <tree> <tests> | missing <tree> <tests> | green <tree>" >&2
        exit 2
        ;;
esac
