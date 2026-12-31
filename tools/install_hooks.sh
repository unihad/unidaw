#!/usr/bin/env bash
# Install the git hooks of unidaw: a stub per hook in the shared hooks folder
# (.git/hooks, valid for every worktree) that runs tools/hooks/<hook> of the
# checkout that commits or pushes — every branch uses its own version
# (docs/decisions/2026-12-05-targeted-tests-on-commit-full-suite-before-push.md).
# A checkout without tools/hooks/<hook> (branch from before) runs the hook that
# was installed before (kept as <hook>.legacy), if there was one.
# Idempotent: a second run changes nothing. Runs at the same time (several
# worktrees set up at once) wait for each other.
# Usage: tools/install_hooks.sh [<repo>]
set -e
repo="${1:-$(cd "$(dirname "$0")/.." && pwd)}"
hooks="$(git -C "$repo" rev-parse --path-format=absolute --git-common-dir)/hooks"
mkdir -p "$hooks"
# lock on the folder itself until this script ends: <hook>, <hook>.new and
# <hook>.legacy are the same files for every worktree
exec 9< "$hooks"
flock 9
marker="# unidaw hook stub (tools/install_hooks.sh)"
for h in pre-commit pre-push; do
    f="$hooks/$h"
    if [ -f "$f" ] && ! grep -qF "$marker" "$f"; then
        mv "$f" "$f.legacy"
        echo "install_hooks: alter Hook $h bleibt als $h.legacy"
    fi
    cat > "$f.new" <<EOF
#!/usr/bin/env bash
$marker
top="\$(git rev-parse --show-toplevel)"
if [ -f "\$top/tools/hooks/$h" ]; then
    exec bash "\$top/tools/hooks/$h" "\$@"
fi
if [ -f "$f.legacy" ]; then
    exec bash "$f.legacy" "\$@"
fi
exit 0
EOF
    chmod +x "$f.new"
    if cmp -s "$f.new" "$f"; then
        rm "$f.new"
    else
        mv "$f.new" "$f"
        echo "install_hooks: $f"
    fi
done
