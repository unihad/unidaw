# Decisions in the project: the agent gets them with the message and asks before it goes against one

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-25
- **Extends:** [2026-12-06 Agent chat in the Flow UI: unidaw starts the local agent CLI](2026-12-06-agent-chat-local-cli.md),
  [2026-12-11 Producer agent](2026-12-11-producer-agent-goal-references-hints.md)

## Context

The user settles things while working on a song: "Vocals stay dry", "No
sidechain on the bass". So far that lived in one chat and was lost with it.
The song goal does not fit: it says where the song should go, a decision says
what must not change on the way. Open were: how the agent gets the decisions,
and whether it may write some down by itself.

## Decision

1. **Decisions belong to the project**: `<project>/decisions.json`, a list of
   lines with ids `d1`, `d2`, … A note like the song goal: no version, no node
   action, no song undo. One list for all nodes of the song tree.
2. **unidaw puts them in front of the user's message**: with the first message
   of a chat and again only when the list or the open project changed. The chat
   shows that they went along. Agents outside the chat find them in `state`,
   the first call of every agent.
3. **The agent keeps to them and asks**: when a request goes against a
   decision it names the decision and asks whether it should change, before it
   touches the song.
4. **The agent writes down what the user settles** and says so. What the agent
   itself finds useful it only suggests; it writes that down after the user
   agrees.
5. **unidaw does not block ops**: a decision is a sentence, not a rule unidaw
   can check.

Rejected:

- Decisions in the system prompt: it is fixed when the chat starts, so a later
  change or another project would not reach the agent.
- Decisions with every message: costs tokens each time and tells the agent
  nothing new.
- Only the instruction to read them: a chat that forgets the call works
  against the decisions.

## Consequences

- How well a decision holds depends on the agent CLI and its model; the user
  sees every op and can take a step back.
- A change while the agent works reaches it with the next message.
