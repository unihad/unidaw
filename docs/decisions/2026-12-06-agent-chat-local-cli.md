# Agent chat in the Flow UI: unidaw starts the local agent CLI, no API key in unidaw

- **Status:** accepted (with the approval of the PR; the choice "start the
  local CLI, no API key in unidaw" was made on 2026-12-06)
- **Date:** 2026-12-06

## Context

Release 0.3 is about the UI for human users. A person in the Flow UI
should be able to talk to an agent that changes the song — the same way
agents already work with unidaw through the MCP server
(`mcp/unidaw_mcp.py`). Two ways were possible: unidaw calls a model API
itself (needs an API key, billing and a model choice inside unidaw), or
unidaw starts the agent CLI the user already has on the computer and that
brings its own sign-in.

## Decision

- unidaw starts the local agent CLI of the user and connects it to the
  unidaw MCP server of the same instance. unidaw holds no API key and no
  account; the CLI brings its own sign-in.
- Supported: Claude Code (`claude`), one process per chat in print mode
  with stream-json on stdin and stdout. Further agent CLIs follow, each
  with its own adapter.
- unidaw finds the CLI itself (PATH and `~/.local/bin`). If none is
  installed, the Agent tab says how to install Claude Code.
- The CLI gets only the unidaw tool (`unidaw_command`), no built-in tools
  (shell, files); everything that would ask for permission is refused.
- The MCP server learns port and config folder of the instance
  (`UNIDAW_PORT`, `UNIDAW_CONFIG`) and reads the session token from there,
  as before ([2026-12-03 MCP plugin keeps reading the per-session
  token](2026-12-03-mcp-token-je-sitzung-bleibt.md)). No token is written
  into the MCP configuration.
- The chat changes nothing in the project by itself: the ops of the agent
  arrive through the MCP server with their own version, node actions and
  undo steps. The chat ops (`agentStatus`, `agentStart`, `agentSend`,
  `agentStop`) count no version and are no undo step.

## Alternatives

- **Model API inside unidaw** (own key, own agent loop): rejected — key
  handling and billing in a local DAW, and a second agent loop next to
  the CLIs that already exist.

## Consequences

- The chat needs python3 for the MCP server; the AppImage ships
  `unidaw_mcp.py` as a resource (`share/unidaw/mcp`).
- Another agent CLI needs its own adapter in `source/AgentCli.cpp`
  (stream format, MCP configuration).
