#!/usr/bin/env bash
# Make a fresh worktree buildable: run once after `git worktree add …`,
# then `bash tests/run.sh` works without manual steps.
#
#   bash tools/worktree_setup.sh [<worktree>]   (default: the repo of this script)
#
# Fetches from the main checkout (git-common-dir) what a worktree lacks:
#   - tracktion_engine/: copy without any .git files (the submodule is
#     empty in the worktree; the gitlink modules/juce/.git points to a
#     .git/modules that does not exist there — with it the JUCE patches do
#     not fit), including .dawd-patches (record of the applied versions,
#     dawd/patches/apply.sh).
#   - dawd/third_party/ (ML components, unversioned): copy.
#   - dawd/models/ (1.1 GB, unversioned, read only): symlink to the
#     main checkout. Without models not all ML tests drop out cleanly.
#   - dawd/build/: CMake configure (Release, ~3.5 min; applies the patches).
#   - git hooks: tools/install_hooks.sh (shared hooks folder of the repo).
# What is already there stays untouched — a second run changes nothing.
set -e
wt="$(cd "${1:-$(dirname "$0")/..}" && pwd)"
main="$(cd "$(git -C "$wt" rev-parse --git-common-dir)/.." && pwd)"
if [ "$wt" = "$main" ]; then
    echo "worktree_setup: $wt ist der Haupt-Checkout, nichts zu tun" >&2
    exit 1
fi
echo "worktree_setup: $wt (Quelle: $main)"

if [ -z "$(ls -A "$wt/tracktion_engine" 2>/dev/null)" ]; then
    [ -f "$main/tracktion_engine/CMakeLists.txt" ] || {
        echo "worktree_setup: $main/tracktion_engine ist leer (git submodule update --init --recursive)" >&2
        exit 1
    }
    rsync -a --exclude=.git "$main/tracktion_engine/" "$wt/tracktion_engine/"
    echo "  tracktion_engine kopiert (ohne .git)"
else
    echo "  tracktion_engine schon da"
fi

if [ -d "$wt/dawd/third_party" ]; then
    echo "  dawd/third_party schon da"
    # a component fetched later in the main checkout (tools/fetch_ml.sh)
    for c in "$main"/dawd/third_party/*/; do
        c="$(basename "$c")"
        if [ -d "$main/dawd/third_party/$c" ] && [ ! -e "$wt/dawd/third_party/$c" ]; then
            rsync -a "$main/dawd/third_party/$c" "$wt/dawd/third_party/"
            echo "  dawd/third_party/$c kopiert"
        fi
    done
elif [ -d "$main/dawd/third_party" ]; then
    rsync -a "$main/dawd/third_party/" "$wt/dawd/third_party/"
    echo "  dawd/third_party kopiert"
else
    echo "  dawd/third_party fehlt auch im Haupt-Checkout (tools/fetch_ml.sh) — ohne ML-Bausteine"
fi

if [ -e "$wt/dawd/models" ] || [ -L "$wt/dawd/models" ]; then
    echo "  dawd/models schon da"
elif [ -d "$main/dawd/models" ]; then
    ln -s "$main/dawd/models" "$wt/dawd/models"
    echo "  dawd/models -> $main/dawd/models"
else
    echo "  dawd/models fehlt auch im Haupt-Checkout (tools/fetch_ml.sh) — ohne Modelle"
fi

if [ -f "$wt/dawd/build/CMakeCache.txt" ]; then
    echo "  dawd/build schon konfiguriert"
else
    cmake -S "$wt/dawd" -B "$wt/dawd/build" -DCMAKE_BUILD_TYPE=Release
fi
# git hooks (shared by all worktrees; idempotent)
bash "$wt/tools/install_hooks.sh" "$wt"
echo "worktree_setup: fertig — weiter mit bash tests/run.sh"
