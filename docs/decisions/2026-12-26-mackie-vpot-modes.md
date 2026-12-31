# Mackie Control: the V-Pots set pan, sends or plugin parameters

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-26
- **Extends:** [2026-12-05 Mackie Control through the engine's profile](2026-12-05-mackie-control-engine-profile.md)
  (there: plugin and send modes not mapped)

## Context

The V-Pots of a Mackie Control only set the pan. The engine's profile has
modes for sends and plugins, but its handlers change the edit past the op
registry. It also knows sends only as numbered buses per track, while a send
in unidaw is an edge of the routing matrix into a module, and it has the mode
buttons one note lower than the published protocol
(Track 0x28, Send 0x29, Pan 0x2A, Plug-in 0x2B, in the
[TouchMCU protocol notes](https://github.com/NicoG60/TouchMCU/blob/main/doc/mackie_control_protocol.md);
the engine's own AlphaTrack profile uses those numbers too). No device was at
hand to check them.

## Decision

- **Buttons as in the published protocol**: Pan (and Track) = pan, Send =
  sends, Plug-in = parameters. EQ and Instrument stay unmapped.
- **Send**: all V-Pots set the send into the same module, one per track
  (`setEdge`, 2 % per step). Cursor left/right chooses the module. A track
  without that send shows "-" and turning does nothing: a turn never creates
  a connection.
- **Plug-in**: the V-Pots set the parameters of one module of the selected
  track (`setParameter`, 1 % per step, a switch one entry per step), 8 per
  device and page. Select = track, cursor up/down = module, left/right = page.
- **The faders stay volume in every mode.** Flip is not mapped.
- **Display**: 1.5 s what the V-Pots are on ("Send to Space 1/2"), then name
  and value per strip; the two-character display says Pn, S1, P1.
- **Also without the buttons**: `mackie {mode, track}` and the rows "V-Pots"
  and "Plugins of" in the settings. The mode is not kept across a restart,
  is no node action and no undo step.

## Consequences

- One V-Pot gesture is one undo step and keeps playback running, like a fader.
- The level meters of the device are off outside Pan: they write into the
  display line that shows the values.
- Display text is ASCII (ä → a, others → ?): a byte above 0x7F would break
  the message. This also fixes track names with umlauts in Pan.
