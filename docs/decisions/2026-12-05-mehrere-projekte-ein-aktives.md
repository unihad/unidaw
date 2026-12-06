# Several open projects: one active project owns transport and devices

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-05

## Context

Until now unidaw held exactly one project: one edit, one song tree, one
undo history. Transport, monitor, recording, plugin windows, the mix of
the audio interface, the audio rate, OSC and the session file all hang on
that one edit. Users and agents want to keep a second song at hand — to
compare, to copy a sound over, or to keep working on one while the other
renders — without closing and reloading.

## Decision

- Several projects can be open at once. Exactly **one is active**: it
  owns the transport, monitor, recording, armed inputs, plugin windows,
  automation recording, interface mix, audio rate and the session file.
- The other open projects are **parked**: edit, song tree, undo history
  and listening state stay loaded, but they compute no audio.
- Opening a project with `keepOpen` parks the running one; `switchProject`
  changes the active project (the old one stops, closes its plugin
  windows and is saved).
- Any command can address an open project with `project` and runs there
  without switching. Ops that need the transport or a device are refused
  in a parked project ("switchProject first").
- Each project keeps its own undo history. Closing the active project
  makes the one parked last active.
- The Flow UI lists the open projects in the project dialog; opening a
  song keeps the running one open.

## Consequences

- No second audio graph runs at the same time: CPU and device stay with
  one song, as before.
- Agents can work in a parked song (edit, render, analyse) while the user
  plays the active one.
- Memory grows with every open project; closing one frees it.
- `newEdit` is refused while other projects are open.
