#!/usr/bin/env bash
# Measure what ccache saves for a fresh worktree: three fresh worktrees one
# after the other (tools/worktree_setup.sh + full build), each timed:
#   1. off   — CCACHE_DISABLE=1 (like a build without ccache)
#   2. cold  — empty cache (fills it)
#   3. warm  — second fresh worktree in another folder against that cache
# The measurement uses its own cache (CCACHE_DIR in the output folder), so the
# numbers do not depend on what the normal cache already holds. Same number of
# compile jobs for all three (UNIDAW_BUILD_JOBS, default like tests/run.sh).
#
#   bash tools/measure_ccache.sh [<ref>=HEAD]
#
# Worktrees are detached at <ref> under ~/.cache/unidaw-measure and removed at
# the end; logs and ccache statistics stay (path in the output). Holds the
# machine-wide build lock (/tmp/unidaw-heavy.lock) for the whole run.
set -e
command -v ccache > /dev/null || { echo "measure_ccache: ccache is not installed" >&2; exit 1; }
ref="${1:-HEAD}"
repo="$(cd "$(dirname "$0")/.." && pwd)"
sha="$(git -C "$repo" rev-parse --verify "$ref^{commit}")"
base="$HOME/.cache/unidaw-measure"
mkdir -p "$base"
out="$(mktemp -d "$base/ccache-XXXXXX")"
export CCACHE_DIR="$out/ccache"
jobs="${UNIDAW_BUILD_JOBS:-$(awk -v n="$(nproc)" '/^MemAvailable:/ { j = int(($2 - 4194304) / 2097152); print (j < 2 ? 2 : (j > n ? n : j)) }' /proc/meminfo)}"
echo "measure_ccache: ${sha:0:9}, $jobs jobs, output $out"

exec 8>/tmp/unidaw-heavy.lock
if ! flock -n 8; then
    echo "waiting for another unidaw build or ML test (/tmp/unidaw-heavy.lock)"
    flock 8
fi

for mode in off cold warm; do
    wt="$out/wt-$mode"
    git -C "$repo" worktree add -q --detach "$wt" "$sha"
    ccache --zero-stats > /dev/null
    s=$SECONDS
    (
        [ "$mode" = off ] && export CCACHE_DISABLE=1
        bash "$wt/tools/worktree_setup.sh" "$wt"
        b=$SECONDS
        nice -n 10 cmake --build "$wt/dawd/build" -j"$jobs"
        echo "$(( b - s ))" > "$out/$mode.setup"
    ) > "$out/$mode.log" 2>&1
    total=$(( SECONDS - s ))
    setup=$(cat "$out/$mode.setup")
    ccache --print-stats > "$out/$mode.stats"   # tab separated: key, value
    ccache --show-stats >> "$out/$mode.log"
    hits=$(awk -F'\t' '$1 == "direct_cache_hit" || $1 == "preprocessed_cache_hit" { h += $2 } END { print h + 0 }' "$out/$mode.stats")
    miss=$(awk -F'\t' '$1 == "preprocessed_cache_miss" { print $2 + 0 }' "$out/$mode.stats")
    echo "$mode: setup $(( setup / 60 )) min $(( setup % 60 )) s, build $(( (total - setup) / 60 )) min $(( (total - setup) % 60 )) s, ccache hits $hits, misses ${miss:-0}" | tee "$out/$mode.result"
    git -C "$repo" worktree remove --force "$wt"
done
echo "cache size: $(du -sh "$CCACHE_DIR" | cut -f1)"
echo "Logs: $out"
