#!/usr/bin/env bash
# Export the public state (decision
# docs/decisions/2026-11-18-oeffentlicher-stand-ohne-historie.md): tree of a
# commit (default main) without the internal paths as a new commit on the
# local branch `public`. The first export has no parent (fresh
# state without history), every further one hangs on the previous export.
#
#   bash tools/export_public.sh [<ref>] [<commit text>]   (default: main, "unidaw <Version>")
#
# Works only with Git objects (own index in a temp file): the
# checkout, main and the submodule tracktion_engine (gitlink) stay as they
# are. Does not push — the maintainer publishes `public`
# (`git push <public> public:main`).
#
# Aborts if the exported tree still contains an excluded path, an
# absolute path into the own home ($HOME/) or a word from the deny list
# `tools/export_public.deny` (one string per line, case-insensitive; the
# list itself is not in the export). Without a change to the tree
# compared to the last export, no commit is created.
set -euo pipefail

# Internal, never in the public state
EXCLUDE=(
    todos                                            # agent logs, session IDs, private paths
    APP.md                                           # internal profile of the app
    AGENTS.md                                        # internal working rules of the agents
    tools/export_public.deny                         # deny list of this script
    docs/vertrieb-und-verkauf.md                     # old closed-source planning
    docs/decisions/2026-10-24-vertrieb-ruht.md
    docs/decisions/2026-11-18-open-source-agpl-spenden.md
    docs/decisions/2026-11-18-klang-analyse-je-hersteller.md  # licences of the sample makers
    docs/decisions/2026-11-18-analyse-ops-auf-gesperrten-samples.md
    docs/sample-bibliothek.md                        # sample disk of the development machine
    docs/feature-longlist.md                         # internal planning
    docs/shorts.md                                   # production of the shorts
    docs/demo-video.md
    docs/decisions/2026-11-23-shorts-statt-demo-video.md
    docs/decisions/2026-12-06-ui-todos-screenshots-storage-box.md  # internal working rule
    docs/decisions/2026-12-07-clean-room-plugin-rebuilds.md  # names the role models of plugin rebuilds
    tools/short
    dawd/plugin-profiles/vst3-357abb5a-presets.json  # Diva catalog (u-he, commercial)
    config                                           # settings of a test instance
    play-src.wav                                     # test leftover
)

ref="${1:-main}"
repo="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo"
commit="$(git rev-parse --verify "$ref^{commit}")"
version="$(git show "$commit:dawd/CMakeLists.txt" | sed -n 's/^project *([a-z]* VERSION \([0-9.]*\).*/\1/p')"
message="${2:-unidaw ${version:-$(git rev-parse --short "$commit")}}"

index="$(mktemp)"
trap 'rm -f "$index"' EXIT
export GIT_INDEX_FILE="$index"
git read-tree "$commit"
# -f: with --cached only the own index changes; without it git compares
# against the checkout and aborts if HEAD differs from $ref in an excluded file
git rm -r -q -f --cached --ignore-unmatch -- "${EXCLUDE[@]}"
tree="$(git write-tree)"
unset GIT_INDEX_FILE

fail=0
for p in "${EXCLUDE[@]}"; do
    if git cat-file -e "$tree:$p" 2>/dev/null; then
        echo "export_public: $p steht noch im Baum" >&2
        fail=1
    fi
done
if hits="$(git grep -I -l -F "$HOME/" "$tree" -- . 2>/dev/null)"; then
    echo "export_public: absolute Pfade ins Home ($HOME/) in:" >&2
    echo "${hits//$tree:/  }" >&2
    fail=1
fi
deny="$repo/tools/export_public.deny"
if [ -f "$deny" ] && hits="$(git grep -I -n -i -F -f "$deny" "$tree" -- . 2>/dev/null)"; then
    echo "export_public: Internes (Sperrliste tools/export_public.deny) in:" >&2
    echo "${hits//$tree:/  }" >&2
    echo "export_public: umformulieren (Maintainer statt Name, Inhalt statt Verweis) oder die Datei in EXCLUDE" >&2
    fail=1
fi
[ "$fail" = 0 ] || exit 1

parent=()
if last="$(git rev-parse -q --verify refs/heads/public)"; then
    if [ "$(git rev-parse "$last^{tree}")" = "$tree" ]; then
        echo "export_public: public ($(git rev-parse --short "$last")) hat schon diesen Stand"
        exit 0
    fi
    parent=(-p "$last")
fi

new="$(git commit-tree "$tree" "${parent[@]}" -m "$message")"
git update-ref -m "export_public: $ref" refs/heads/public "$new" ${last:+"$last"}
echo "export_public: public = $(git rev-parse --short "$new") ($message, aus $ref $(git rev-parse --short "$commit"))"
