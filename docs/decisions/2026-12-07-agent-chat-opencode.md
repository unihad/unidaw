# Agent chat: OpenCode as the second CLI, one process per message

- **Status:** accepted (with the approval of the PR; the choice "OpenCode
  as the second agent CLI" was made on 2026-12-06)
- **Date:** 2026-12-07
- **Extends:** [2026-12-06 Agent chat in the Flow UI: unidaw starts the local agent CLI](2026-12-06-agent-chat-local-cli.md)

## Context

The agent chat in the Flow UI starts the agent CLI of the user with the
unidaw MCP server. Until now only Claude Code was supported. OpenCode
(`opencode`, measured with v2.4.5) works differently: `opencode run` handles
one message and ends; there is no input stream for a whole chat. It has
no flag for its own configuration file, and a project configuration
(`opencode.json`) would write into a folder of the user.

## Decision

- unidaw detects `opencode` like `claude` (PATH and `~/.local/bin`) and
  offers it in the CLI choice of the Agent tab. With both installed, the
  default stays the first one (Claude Code).
- **One process per message:** `opencode run --standalone --format json
  [--session <id>] <message>`. The session id comes from the events of the
  first run; the next message continues it with `--session`. A new chat
  (Start after Stop) is a new session. The end of the process is the end
  of the turn: exit code 0 = done, otherwise the last stderr line is the
  error, and the chat keeps running.
- **Configuration through `OPENCODE_CONFIG`:** unidaw writes
  `<config>/agent/opencode-<port>.json` and passes it in the environment.
  It is read only with `--standalone` (private server) and is mixed with
  the user's own configuration (model, sign-in). Nothing is written into a
  project folder.
- **Same limits as with Claude Code:** the MCP server `unidaw` as a local
  server with `codemode: false` (the tools directly, not inside the execute
  tool); permission rules refuse everything (`*`) and allow only
  `unidaw_unidaw_command` — the last matching rule wins, so nothing asks.
- OpenCode has no flag for an added system prompt: the first message of a
  session starts with the same instructions that Claude Code gets with
  `--append-system-prompt`. The chat shows only the text of the user.

## Alternatives

- **Project configuration `opencode.json` in the working folder:**
  rejected — it would write into a folder of the user.
- **`--auto` instead of permission rules:** rejected — it allows every
  tool that is not denied (shell, files).

## Consequences

- `AgentCli` knows two modes: one process for the whole chat (Claude Code)
  and one process per message (OpenCode); `handleRunJson` reads the events
  of `opencode run`.
- `OPENCODE_CONFIG` is not in the documentation of OpenCode v2; a later
  version has to be checked again with a real run.
