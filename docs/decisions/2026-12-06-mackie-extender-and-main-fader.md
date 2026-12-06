# Mackie Control extenders, and the master fader sets Main

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-06
- **Extends:** [2026-12-05 Mackie Control through the engine's profile](2026-12-05-mackie-control-engine-profile.md)
  (there: master fader and extenders not mapped)

## Context

A Mackie Control Universal has 8 channel faders and a master fader. A
Mackie Control XT (extender) adds 8 more faders with its own MIDI port;
up to three sit next to one MCU. The engine ships the XT profile
(`te::MackieXT`): it hands the XT's messages to the MCU profile with its
device index and sends the MCU's output for those channels to the XT.

unidaw had no fader for Main. The engine's master volume is kept at 0 dB
and the render leaves it out
([2026-10-26 Master volume 0 dB](2026-10-26-master-0db.md)). Main
itself is a bus track of the routing matrix (`dawd main`) with its own
volume plugin, which the render, `analyze` and playback all go through.

## Decision

- **Extenders**: `mackie {extenders: 0..3}` sets how many XTs sit next
  to the MCU; `mackie {xt: k, input?, output?}` chooses the ports of XT
  k like those of the MCU. XT k takes channels `8k + 1 .. 8k + 8` (XT 1 =
  tracks 9–16 of the bank). Faders, V-Pots, Mute/Solo and fader touch of
  an XT map like those of the MCU; the bank buttons move all faders at
  once (engine). The number and the ports are a setting of the computer
  (engine settings in the config folder), like the MCU's: no node action,
  no undo.
- **One port, one device**: a port the MCU or another XT already uses
  is an error; the engine would otherwise take it away silently.
- **Master fader = Main**: the master fader of the MCU (pitch bend
  channel 9) sets the volume of Main through a new op `mainMix
  {volumeDb}` — the fader of the Main bus track, −100..6 dB. It is part
  of the song like a track fader: process action "Song: Mix", one undo
  step per gesture, in the render and in every measurement. The engine's
  master volume stays at 0 dB and is not used.
- **UI**: the Main strip of the Mixer tab gets a fader (`mainMix`); the
  audio popover gets "Extenders" and per XT the rows "XT k in / out".

## Consequences

- Playback and render stay the same file: lowering Main lowers both.
- A song with Main below 0 dB measures quieter in `analyze` — that is
  the mix, not a monitor level. A monitor volume (device only) would need
  its own control and is not part of this decision.
- `mackie_flow` checks an XT fader on track 9, its back channel and
  echo filter, the master fader on Main with its motor fader, one undo
  step per master gesture and the level of Main in `analyze`, on the
  loopback; test project and guide `mackie-extender`.
