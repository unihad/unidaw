# unidaw — other DAW interfaces and the agent UX

Comparison with the MCP interfaces of other DAWs: what unidaw can adopt and
what not. As of 2026-10-13. This file is a reading reference for agents
that build features for unidaw — those servers are **not installed**.

## The compared servers

- **reaper-mcp** — github.com/bonfire-systems/reaper-mcp — MIT, 60 tools in
  9 categories (Project, Tracks, Track Templates, MIDI, FX, Audio, Mixing,
  Rendering, Mastering, Analysis). Needs REAPER 7+.
- **ableton-mcp** — github.com/ahujasid/ableton-mcp — MIT, 3.2k stars.
  Needs a running Ableton Live with a remote script.
- **LivePilot** — github.com/dreamrec/LivePilot — BSL-1.1 (source-available,
  not open source), 474 tools, macOS + Windows.

**Why no installation:** all three need their host DAW (REAPER 7+,
running Ableton; LivePilot only macOS/Windows) — on Linux they are
connected to nothing. The value lies in the tool lists, and those are in
the repos: clone, read, compare operations. That is enough as a
reference.

## Lessons for unidaw

1. **Keep the context budget small.** In normal sessions LivePilot only
   advertises 28 entry points instead of all 474 tool schemas — the rest
   stays searchable and callable. dawd's two-tool design (`unidaw_start` +
   `unidaw_command` with `listOps` as the op table) is more right than one
   tool per op; the op reference grows in `listOps` and here in the docs,
   not in ever larger tool descriptions.
2. **Analysis ops are the next lever.** reaper-mcp has six analysis tools
   (`analyze_loudness`, `analyze_dynamics`,
   `analyze_frequency_spectrum`, `analyze_stereo_field`,
   `analyze_transients`, `detect_clipping`); unidaw only has `peak`.
   Agents that make mix or delivery judgements need measurable numbers
   instead of sound descriptions. Add them as ops in `Processing.cpp` —
   processing already runs headless (renderToFile pattern). Matches the
   long list (LUFS as M).
3. **Results with labels.** LivePilot splits analysis reports into
   measured audio, heuristics and artistic judgement. For dawd's analysis
   ops this means: measurable fields in the answer, no prose —
   interpretations are called that.
4. **No decorative parameters.** LivePilot v1.30 removed decorative
   parameters ("options that mean something"). Rule for the op registry:
   every parameter must change the result, otherwise it goes.
5. **Batch/macro op confirmed.** reaper-mcp agents call set operations in
   chains — dawd's batch op saves exactly these round trips. Implemented
   2026-10-14: `batch {commands, stopOnError?}`.
6. **Song tree instead of track templates.** reaper-mcp uses track
   template files (FX state, routing, folder structure). dawd's equivalent
   is the song tree with the favorite path (`treeFavorite`) — already
   there, do not build it twice.
