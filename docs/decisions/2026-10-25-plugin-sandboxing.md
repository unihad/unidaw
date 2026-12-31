# Plugin sandboxing: third-party plugins in their own processes

- **Status:** accepted — option C (2026-10-25)
- **Date:** 2026-10-25 (proposal by the agent, decided by the maintainer)
- **Concept and evidence:** [docs/plugin-sandboxing.md](../plugin-sandboxing.md)

## Context

The Tracktion Engine hosts third-party plugins (VST3, LV2) in the dawd
process. A crash in the plugin ends the daemon. On 2026-10-25 u-he Diva
took dawd-7400 down three times (segfault when reopening the editor,
fixed in 0529b9f). systemd restarted it, the session came back, the song
was stopped, the windows were closed.

Findings (details and evidence in the concept):

- Engine and JUCE offer no out-of-process hosting for audio, only the
  plugin scan in a child process (dawd does not use it) and IPC classes.
- Hook point without an engine patch: `PluginManager::createPluginInstance`.
- Measurement `bench/sandbox`: a block can go synchronously within the
  same block to another process and back — no extra latency; overhead per
  plugin ~50 µs median, ~0.1 ms max (512 frames, real-time priority);
  chain of 8 at 64 frames up to 22 % of the budget.
- Restarting dawd is fast: 0.05 s until `ping`, `treeOpen` with 6
  third-party plugins 0.52 s.

## Options

| Option | What | Effort |
| --- | --- | --- |
| A | Recovery only (path d): assign the crash to the plugin, block list against crash loops, position and windows back after the restart; plus plugin scan in a child process | M + S–M |
| B | A now, sandbox (plugins in host processes) later if needed | as A, later XL |
| C | Sandbox now (grouping as a setting, default "per plugin") | XL |
| D | Change nothing (autosave + restart as today) | 0 |

## Decision (2026-10-25)

**Option C: sandbox now.** Third-party plugins (VST3, LV2) run in their own
host processes. Implementation following the concept: synchronous within
the block (no extra latency), host process = dawd binary in its own mode,
hook point `PluginManager::createPluginInstance`, grouping as a setting
(default "per plugin", exceptions "single" and "in dawd" per plugin). The
recovery building blocks from A (assign a crash to a plugin, block list
against crash loops, plugin scan in a child process) are part of it.

**After a crash** (question 2): dawd does not continue playing on its own.
Position and open windows come back, the transport stays stopped. If only
a plugin host crashes, dawd keeps running; the plugin is reloaded (state
from the last snapshot) or stays silent with a hint — details in the
implementation.

## Recommendation of the agent (before the decision)

**B.** A fixes the pain of 2026-10-25 without touching the audio path,
undo and render. The sandbox comes when crashes cost work despite A, more
unsafe third-party plugins are added or sales start.
Then: synchronous within the block, host
process = dawd binary, grouping as a setting (default "per plugin",
exceptions "single" and "in dawd" per plugin).

## Consequences (for C)

- New todo "crash recovery" (assignment, block list, workspace back, op
  to unblock with UI, test with a crashing TestGain) and "plugin scan in a
  child process".
- `ARCHITECTURE.md` (crash protection) and `docs/engine-bewertung.md`
  (open) point to this decision.
- The sandbox stays as package 5 and in the long list; correct the effort
  there from M/L to XL.
- For C (2026-10-25): implementation in phases. Effort XL.
