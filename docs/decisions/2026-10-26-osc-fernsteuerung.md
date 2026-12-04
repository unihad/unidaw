# OSC remote control: fixed addresses, by default only this machine

- **Status:** accepted — implemented
- **Date:** 2026-10-26

## Context

Live playing via OSC (feature long list, older DAW decision). OSC has no
login: whoever can send packets to the port controls dawd.

## Decision

- OSC is **off by default** and only listens on **127.0.0.1**. Only
  someone who explicitly sets `oscSettings {address}` opens the network.
- From the network only senders on the **list of allowed IPs** count
  (`oscSettings {allow}`); 127.0.0.1 is always allowed, empty = only this
  machine. Foreign packets are dropped and counted.
- There are only **fixed addresses under `/dawd/`**: transport,
  section/marker, track mix, plugin parameters. No general op
  pass-through, nothing with files, projects or the daemon.
- Names are in the path, `_` stands for a space, tracks also work by
  index.
- Values have the units of the API (dB, −1..1, parameters 0..1); plus
  `/dawd/track/<n>/fader 0..1` with the curve of the UI fader, because OSC
  apps mostly send 0..1.
- Every address runs through `executeOp`: same guards, same undo, same
  log, auto-branch as in the UI. One fader gesture is one undo step.
- Auto-branch for OSC faders stays as in the UI; watch it in the first
  live test.

## Consequences

- No return channel to the app (motor faders or similar) until it is
  needed.
- A new OSC address needs one line in `Osc.cpp`, the docs and a test.
