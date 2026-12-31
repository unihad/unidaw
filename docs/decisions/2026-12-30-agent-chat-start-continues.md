# Agent chat: Start after Stop continues the conversation

- **Status:** valid (with the approval of the PR)
- **Date:** 2026-12-30
- **Extends:** [2026-12-06 Agent chat in the Flow UI: unidaw starts the local agent CLI](2026-12-06-agent-chat-local-cli.md)

## Context

Stop is the only way to end a running answer. It ends the CLI, and Start
began a new session: the chat still showed the old messages, but the agent
did not know them, and nothing said so.

Measured with Claude Code 2.1.358 (`-p`, stream-json): after SIGTERM in the
middle of an answer, also of the very first one, `--resume <session>` goes on
in the same session and knows the message that was stopped. An unknown
session ends the CLI with exit 1 and "No conversation found".

## Decision

- `agentStart` with the same CLI continues the last conversation, after Stop
  and after a crash.
- A new conversation is a choice of its own: button New chat, `new: true`.
- The chat says at every start whether the agent knows the messages above.

## Alternatives

- **Only show the cut:** rejected - who stops a wrong answer wants to correct
  it, not to explain everything again.
- **End the answer without ending the CLI:** open; it needs the control
  messages of the CLI and does not help OpenCode, one process per message.

## Consequences

- unidaw keeps the session in memory only: after a restart of unidaw the chat
  is empty and the first start is a new conversation.
