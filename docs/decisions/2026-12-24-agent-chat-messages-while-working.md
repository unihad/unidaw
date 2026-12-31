# Agent chat: messages while the agent works join the running step

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-24
- **Extends:** [2026-12-06 Agent chat in the Flow UI: unidaw starts the local agent CLI](2026-12-06-agent-chat-local-cli.md),
  [2026-12-07 Agent chat: OpenCode as the second CLI, one process per message](2026-12-07-agent-chat-opencode.md)

## Context

While the agent worked, the chat refused a message ("agent busy"): the user
had to wait until it was done. A correction or an addition should reach the
agent during its work.

Measured with Claude Code 2.1.358 (`-p`, stream-json both ways, a slow MCP
tool):

- A message on stdin during a tool call reaches the agent together with the
  next tool result, in the same turn; there is one `result` event for both.
- A message during an answer without a further tool call: the turn ends, then
  the CLI starts the next turn with it by itself (several messages together).
- With `--replay-user-messages` the CLI repeats every message on stdout at the
  moment the agent gets it, with the `uuid` that came with it.

`opencode run` handles one message per process and has no open input.

## Decision

- `agentSend` accepts a message at any time while the chat runs. While the
  agent works the message waits (`waiting: true`); the event `delivered` says
  when the agent got it. The chat shows both states.
- Claude Code: unidaw passes the message on at once and reads its arrival from
  the replayed message. OpenCode: unidaw keeps the messages and starts the
  next process with all of them when the running one has ended.
- **A step of the chat is one piece of work, not one message:** a message that
  reaches the agent during its work joins the running step. Its changes are in
  the same box, and "Undo this step" takes all of them back. A message that
  comes too late for the step opens the next one.
- Messages have a number of their own. `done` lists the numbers it answered:
  whoever waits for an answer looks for the number, because the step of a
  waiting message is not known when it is sent.
- Stop drops messages that still wait; the chat says that they were not read.

## Alternatives

- **A step per message, also in the middle of the work:** rejected. After the
  second message the agent goes on with the first request too, so its changes
  cannot be told apart, and undoing the first step would be blocked by the
  second.
- **unidaw keeps the messages for Claude Code too and sends them at the end:**
  rejected. The agent would first finish work that the user already corrected.
- **Interrupt the running turn:** rejected. The work done so far would be cut
  off; Stop is there for that.

## Consequences

- `--replay-user-messages` is needed; if a later CLI version stops repeating
  the messages, they stay marked as waiting although the agent got them.
- Speak up (hints that go to the agent by themselves) still waits until the
  agent is idle: an automatic turn must not get into the user's request.
