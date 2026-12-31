# Sourced by tools/hooks/pre-commit and tools/hooks/pre-push: the one list of
# paths whose change needs no test run
# (docs/decisions/2026-12-14-md-changes-without-suite.md).
# - docs_re: everything in the folders todos and docs, and any .md file.
# - runtime_re: .md files that unidaw or the suite read and so still need
#   the suite — THIRD_PARTY_LICENSES.md (built into the binary, op about),
#   everything under dawd/ (plugin profile notes, bundled UI files) and
#   recipes/ (recipe catalog).
docs_re='^(todos|docs)/|\.md$'
runtime_re='^(dawd|recipes)/|^THIRD_PARTY_LICENSES\.md$'

# docs_only: stdin = paths, one per line (empty lines ignored). True if every
# path is documentation (docs_re and not runtime_re); also true without paths.
docs_only () {
    local paths
    paths="$(grep -v '^$')"
    [ -z "$paths" ] && return 0
    ! printf '%s\n' "$paths" | grep -qvE "$docs_re" &&
        ! printf '%s\n' "$paths" | grep -qE "$runtime_re"
}

# needs_tests: stdin = paths, one per line; prints the others, whose change
# needs a test run (tools/hooks/push_tests.py)
needs_tests () {
    local paths
    paths="$(cat)"
    { grep -vE "$docs_re" <<< "$paths"; grep -E "$runtime_re" <<< "$paths"; } | grep -v '^$' | sort -u
}
