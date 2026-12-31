# Mackie Control through the engine's profile, every change through the op registry

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-05

## Context

The Tracktion Engine ships control surface profiles
(`control_surfaces/types/`: Mackie MCU and XT, Mackie C4, Novation, Icon
and others) behind `ExternalControllerManager`. unidaw used none of them.
Many hardware controllers speak the Mackie Control (MCU) protocol. The
engine's own handlers change the edit directly (volume plugin of the
track, transport, track mute) — past unidaw's op registry, so without
undo, node actions, auto-branch, guided steps or event log, and for a
MIDI track on the wrong fader (unidaw's fader sits behind the
instrument). Which other makers' devices have a Mackie mode is not
checked here; unidaw is tested against the protocol only.

## Decision

- **The engine's MCU profile speaks to the device**: unidaw switches the
  profiles on at build time (`TRACKTION_ENABLE_CONTROL_SURFACES=1`), lets
  the engine start none by itself and registers one own profile derived
  from `te::MackieMCU`. The profile keeps the protocol: motor faders,
  V-Pot rings, LEDs, track names on the display, banks of 8 channels.
- **Every change from the device runs through `executeOp`**: the
  derived profile takes over the incoming messages (`acceptMidiMessageInt`).
  Fader = `trackMix volumeDb` on the engine's fader curve, V-Pot = pan
  (0.02 per step), Mute/Solo = `trackMix` listening aids, Play/Stop/Record
  = `play`/`record` (record from the start of the section under the
  playhead). One fader gesture (touch to release, or pauses under 1 s)
  is one undo step; across an auto-branch playback keeps running.
- **Not mapped** (ignored, counted): master fader (since 2026-12-06: Main, see below), plugin/send
  modes (since [2026-12-26](2026-12-26-mackie-vpot-modes.md) mapped), marker mode, flip, editing, zoom, markers, automation and the other buttons —
  the engine would change the edit directly there. Bank and Channel
  buttons and the device-ready message stay with the engine.
- **Feedback from unidaw's fader**: the values sent to the motor faders
  and rings come from the fader unidaw sets for the track (for a MIDI
  track behind its instrument), checked every 60 ms.
- **Channels** are the user tracks without lanes, in the order of the song.
- **Off by default.** `mackie {input, output}` (or the rows "Mackie in /
  out" in the audio settings) chooses the ports; the engine keeps them in
  `Settings.xml` of the config folder. A setting of the computer: no node
  action, no undo.
- Extenders (Mackie XT) and the other engine profiles are not part of
  this decision. Extenders and the master fader: [2026-12-06](2026-12-06-mackie-extender-and-main-fader.md).

## Consequences

- A port used by the MCU is not offered as a normal MIDI input.
- On the Midi Through loopback (test instance) unidaw hears its own
  output. An echo filter drops incoming messages equal to one sent in the
  last 1.5 s; mute/solo LEDs are sent only on a change. A button press is
  velocity 0x40 or more (the device sends 0x7f) — an LED "off" comes back
  through the ALSA/UMP path as velocity 1.
- `mackie_flow` checks the mapping, the feedback and the echo filter on
  the loopback; the test project `mackie-control` and its guide lead
  through the check at a device.
