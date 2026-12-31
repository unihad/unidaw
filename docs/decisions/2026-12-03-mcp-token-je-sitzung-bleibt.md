# MCP plugin keeps reading the per-session token from the machine

- **Status:** accepted (with the approval of the PR; choice "so-lassen"
  (leave as is) on 2026-12-03)
- **Date:** 2026-12-03, draft by Claude Code

## Context

The validate step in Anthropic's plugin directory reports for `mcp/`: the
plugin reads a credential from the user's machine (`UNIDAW_TOKEN` or
`<config>/api-token-<port>`, `token()` in `mcp/unidaw_mcp.py`). The
checklist
(https://claude.com/docs/plugins/pre-submission-checklist.md, "Review what
the plugin runs and connects to") wants a `userConfig` option with
`sensitive: true` instead. The finding there is "held for a reviewer",
not a blocker.

The token is not an account credential: unidaw creates it anew on every
start (32 random bytes, unless `UNIDAW_TOKEN` is set), writes it with
permissions 0600 to `<config>/api-token-<port>` and only accepts it on
127.0.0.1 (`sessionToken()` in `dawd/source/main.cpp`; `ARCHITECTURE.md`,
section Securing the localhost API). A fixed value from `userConfig`
would be wrong after the next restart of unidaw.

## Decision

- The plugin keeps reading the token from the machine on every call. No
  `userConfig` option, no fixed token in unidaw.
- When submitting to the directory we explain the finding with the text
  in [`docs/mcp-veroeffentlichen.md`](../mcp-veroeffentlichen.md), section
  "Plugin directory: token finding".

## Alternatives

- **Fixed token**: unidaw gets a token that the user creates once and
  enters in the plugin via `userConfig`; likewise `manifest.json` of the
  MCPB bundle. Rejected: one more step at installation, changing the
  token means reconfiguring the plugin, and a fixed token is weaker than
  one per session.

## Consequences

- Installation via the marketplace (`claude plugin install unidaw@unihad`)
  and the MCPB bundle stay as they are.
- If the reviewer holds the finding despite the explanation, the question
  comes up again (then with the alternative above). As long as unihad is
  not a "Verified organization", the directory does not accept local MCP
  servers anyway.
