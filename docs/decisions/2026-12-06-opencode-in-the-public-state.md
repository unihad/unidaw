# opencode may appear in the public state

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-06
- **Extends:** [2026-12-03 Public state without internal workflows and references](2026-12-03-oeffentlicher-stand-ohne-internes.md)

## Context

The agent chat in the Flow UI starts a local agent CLI with the unidaw
MCP server. Besides Claude Code it shall also start opencode. The deny
list of the export (`tools/export_public.deny`) blocked the word
"opencode" in every exported file, because the word stood for internal
workflows of the development. Code, tests, UI text and docs for opencode
as a supported CLI would have made the export fail.

## Decision

1. **The product name opencode is allowed** in every exported file:
   code, tests, UI text, docs, decisions. It names a third-party CLI that
   unidaw supports, like Claude Code.
2. **Internal references stay blocked** by other entries in the deny
   list: compound terms for the internal workflow around the tool
   (sessions, handoffs, internal helper commands) instead of the bare
   name. Public text speaks of opencode only as a CLI that a user
   installs and unidaw starts.

## Consequences

- The agent chat can detect and start opencode; its tests and docs pass
  the export.
- Whoever writes about opencode in an exported file checks that the text
  describes the product, not the development process. The export still
  aborts on the blocked compound terms.
