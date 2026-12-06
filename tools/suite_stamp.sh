#!/usr/bin/env bash
# Stamp of the last green full suite of this checkout
# (docs/decisions/2026-12-05-targeted-tests-on-commit-full-suite-before-push.md).
#
#   suite_stamp.sh tree          tree hash of the working tree (tracked and
#                                untracked files, without ignored ones)
#   suite_stamp.sh mark <tree>   note <tree> as green (tests/run.sh after a
#                                green full run whose tree did not change)
#   suite_stamp.sh check <tree>  exit 0 if <tree> is the green one
#
# The stamp lives in the git folder of the checkout (per worktree), not in
# the tree. Outside a git checkout: tree prints nothing, check fails.
set -e
cd "$(dirname "$0")/.."
stamp="$(git rev-parse --git-path unidaw-suite-green 2>/dev/null)" || exit 1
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
        [ -n "$2" ] && echo "$2" > "$stamp"
        ;;
    check)
        [ -n "$2" ] && [ -f "$stamp" ] && [ "$(cat "$stamp")" = "$2" ]
        ;;
    *)
        echo "usage: $0 tree | mark <tree> | check <tree>" >&2
        exit 2
        ;;
esac
