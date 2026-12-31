#!/bin/bash
# Deletes the generated files of a test project: the folder
# <config>/test-projects/<name>/ with every copy that openTestProject built
# there. The definition dawd/test-projects/<name>.json stays, so the project
# can be built again later. If the running unidaw has one of these copies
# open — active or parked next to another song —, it is closed first
# (treeClose), so nothing writes into the deleted folder.
#   tools/test_project_cleanup.sh <name>
#   tools/test_project_cleanup.sh --dir <name>   only prints the folder
# Environment: UNIDAW_CONFIG (default as unidaw: ~/.config/unidaw, or
# ~/.config/dawd if only that one exists), UNIDAW_PORT (default 7400).
# Ends with exit 0 also if the folder is already gone.
set -euo pipefail
print_only=
if [ "${1:-}" = "--dir" ]; then print_only=1; shift; fi
name=${1:-}
[[ "$name" =~ ^[a-z0-9-]+$ ]] || { echo "usage: $0 [--dir] <name> (a-z, 0-9, -)" >&2; exit 2; }
config=${UNIDAW_CONFIG:-}
if [ -z "$config" ]; then
    config=$HOME/.config/unidaw
    if [ ! -d "$config" ] && [ -d "$HOME/.config/dawd" ]; then config=$HOME/.config/dawd; fi
fi
dir="$config/test-projects/$name"

if [ -n "$print_only" ]; then
    echo "$dir"
    exit 0
fi

if [ ! -e "$dir" ]; then
    echo "nothing to delete: $dir"
    exit 0
fi

port=${UNIDAW_PORT:-7400}
token_file="$config/api-token-$port"

unidaw_cmd () {
    curl -s -m 30 -X POST -H "Authorization: Bearer $(cat "$token_file")" "127.0.0.1:$port/command" -d "$1"
}

if [ -r "$token_file" ]; then
    # All open projects (active and parked, listProjects) below the folder
    open=$(unidaw_cmd '{"op":"listProjects"}' 2>/dev/null \
           | python3 -c 'import json, sys; [print(p["dir"]) for p in json.load(sys.stdin).get("projects", [])]' 2>/dev/null || true)
    while IFS= read -r p; do
        case "$p" in
            "$dir"/*)
                body=$(python3 -c 'import json, sys; print(json.dumps({"op": "treeClose", "project": sys.argv[1]}))' "$p")
                unidaw_cmd "$body" | grep -q '"ok": *true' \
                    || { echo "could not close the open copy $p — close it in unidaw first" >&2; exit 1; }
                echo "closed the open copy: $p" ;;
        esac
    done <<< "$open"
fi

rm -rf -- "$dir"
echo "deleted: $dir"
