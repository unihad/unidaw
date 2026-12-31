# The Timeline edits the song structure, the editors edit what sounds in a clip

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-20

## Context

The Timeline offered both kinds of actions on a clip: the clip bar had Q
(quantize) next to duplicate and delete, the ± popover mixed name, start,
length and copy with gain, fades, transpose, speed, loop, warp, clip FX and
the live clip plugins, and the loop bar and the warp markers of an audio
clip could be dragged right in the lane. The Audio editor and the Notes
panel did part of the same again. It was not clear where to look for what.

## Decision

The **Timeline** keeps only actions that change the structure of the song:
sections, tempo and time signature, markers, tracks and lanes, and clips as
a whole — place, move, trim the edges, copy, duplicate, split, delete,
rename, favorite, crossfade with the neighbour, render to a file. Actions
that make new tracks out of a clip (transcribe to MIDI, split into stems)
stay too: they add lanes and leave the clip as it is.

What changes the **content** of a clip moves into the editors:

| Action (before in the Timeline) | Now |
|---|---|
| Q quantize (clip bar, MIDI) | Notes panel: ± (Clip settings) → Quantize (Shift+click asks for grid, strength, swing) |
| Gain dB, Transpose (± popover, MIDI) | Notes panel: ± (Clip settings) |
| Gain, fades, fade curve, reverse, normalize, transpose, speed, follow tempo, loop and passes, warp, clip FX, clip plugins (± popover, audio) | Audio editor: Clip settings (gain, fades, reverse, normalize, loop and warp also as handles and buttons there) |
| Dragging the loop bar (loop range, offset) | Audio editor: loop bar |
| Dragging a warp marker | Audio editor: warp markers |

- The ± popover of the Timeline holds name, start, length, copy at,
  favorite, crossfade and the 3D spectrum (it only shows the clip). A line
  in it says where the content settings are.
- In the Timeline the loop restarts and the warp markers stay visible,
  but they no longer react to the mouse.
- A double-click on a clip opens its editor (unchanged): MIDI the Notes
  panel, audio the Audio editor.
- No op changes: both places call the same ops as before, the backend
  checks the rules.

## Consequences

- Guides that led through the ± popover to a content field open the
  editor first (double-click) and then Clip settings.
- Agents are not affected: they use the ops.
- A new clip action is sorted by this rule: structure in the Timeline,
  content in the editor of the clip type.
