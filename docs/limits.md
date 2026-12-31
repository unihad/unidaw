# Limits of unidaw

How much fits into a song before it stutters or gets slow, measured on
2026-12-29 at commit `51f0ea07`, after the fixes and the five steps of
[which limits to move](decisions/2026-12-29-which-limits-to-move.md), and
compared with the first measurement on 2026-12-28. Machine: AMD Ryzen 7 4800H
(8 cores, 16 threads), 30 GB RAM, Linux, PipeWire. Buffer 512 samples at 48 kHz
unless named. To repeat: `bench/limits/README.md`.
How to move the limits: [limits-strategies.md](limits-strategies.md).

**A number in brackets is the one of 2026-12-28.** It is there when it differs by
more than 20 %. No bracket: about the same, or not measured then.

**The short version**

- A song with 60 tracks and 146 modules plays clean at 39 % load: a fader takes
  20 ms (2.1 s before), an undo 0.9 s (4.6 s). At 80 tracks and 194 modules it
  still plays clean at 49 %, an undo takes 1.2 s.
- Next comes a limit of the engine: 400 tracks in a song, and every module and
  group counts as one. Sends, groups and sidechains end there, with a clear error.
- Buffer 64: 45 tracks play clean at 83 % load, 60 drop out
  (at 45 there was one dropout before).
- In the Flow UI 128 instrument tracks work: a fader takes 0.16 s while playing
  (at 96 it took 1.5 to 2 s before a fix, see "Waiting while playing").
- Zooming stays the first thing to get jerky with many clips: 30 frames/s at
  1,280 clips (10 before), 18 at 2,560 (4 before).
- Analyses of more than 60 s of audio run in the background: other commands wait
  at most 0.3 s (up to 10 minutes before).
- Slower than before: scrolling with many clips and opening a song with 2,560
  clips, see "What got slower".

| Size | Works | Gives in at | What gives in first | Worked on 2026-12-28 |
|---|---|---|---|---|
| Song with effects | 60 tracks, 146 modules | 80 tracks, 194 modules | main thread: undo 1.2 s; the audio is clean | 30 tracks, 74 modules |
| The same, buffer 64 | 45 tracks, 110 modules | 60 tracks, 146 modules | CPU: dropouts | 30 tracks, 74 modules |
| Audio tracks without effects | 256 | 384 | main thread: undo 2.1 s | 64 |
| Warped or stretched tracks | 64 | 128 | CPU: dropouts | 64 |
| Recording at once | 64 tracks | 128 | start takes 1.9 s; all takes are complete | 12 |
| Clips per track | 1,500 | 1,501 | engine limit: refused with an error | 1,500, the next one was missing without an error |
| Sends from one track | 391 | 392 | engine limit: 400 tracks, refused with an error | 13 |
| Groups | 128 | 190 | engine limit: 400 tracks, refused with an error | 32 |
| Sidechains | 128 | 190 | engine limit: 400 tracks, refused with an error | 32 |
| Effects in a row | 384 | not reached | 90 % audio load | 128 |
| Notes in a clip | 16,000 | 64,000 | main thread: writing takes 13 s | 4,000 |
| LFOs, automation curves | 512 | 1,024 | CPU: dropouts | 256 |
| Nodes in the song tree | 1,000 | not reached | – | 300 |
| Undo | about 50 steps | – | history ends | the same |
| Flow UI, instrument tracks | 128 | 160 | main thread: fader while playing 0.27 s | 16 |
| Flow UI, opening | 96 instrument tracks (1.3 s) | not reached | – | 48 (10 s) |
| Flow UI, zoom at 30 frames/s | 1,280 clips | 2,560 clips (18 frames/s) | browser: drawing the timeline | 320 |
| Six stems at once | 60 s of audio | more | refused; 12 min and 7.8 GB RAM for 60 s | the same (10 min) |

**How to read the numbers.** Set before measuring: playing breaks at the first
dropout that a second window repeats. Reading is slow above 100 ms, editing
above 1 s, opening above 10 s, the UI below 30 frames per second or above
200 ms to react. `state` in the tables is the reply
the Flow UI asks for, without the cells of the routing matrix (on 2026-12-28 it
still had them); it is above 100 ms with 128 groups, 384 tracks, 2,560 clips,
512 curves or 50,000 automation points. The table does not count it as the limit. *Audio load* is the time of an audio cycle (99th percentile)
in percent of the buffer. The numbers are guide values: two runs of the same
plugin differed by up to about 20 %. Above 98 % load the engine goes silent
instead of crackling; unidaw says so (`overload` in `state`, a bar in the Flow
UI). Everything that looked worse than on 2026-12-28 was measured two more times; such
a row shows the middle of the three runs.

## What got slower

Repeated, and slower by more than 20 % each time:

| What | 2026-12-28 | now |
|---|---|---|
| Scrolling with 2,560 MIDI clips, frames/s | 47 | 36–38 |
| Opening a song with 2,560 audio clips, ms | 189 | 227–233 |
| Opening a song with 2,560 MIDI clips, ms | 148 | 188–217 |

The timeline has only the clips near the view in the page, so scrolling has to
draw new ones. In return zooming is three to four times as fast. Why
opening a song takes longer is not known.

**Not slower, although the table looks like it:** the audio load of 32 tracks in
"Buffer size". The old build (from the evening of 2026-12-28) and the new one
were measured in turn, each 20 s after its start. Both gave the same: 22 and 21 %
at buffer 512, 34 and 34 % at 256, 58–62 and 60 % at 64. With buffer 32 both drop
out at 32 tracks. Without those 20 s the old build gave the low values again in
nine of ten runs, so the load depends on how long unidaw has been running when
the window starts. The old values at 32 tracks were too low by up to half.

Opening the MIDI editor is not slower either: the first runs on 2026-12-29 gave higher
times because they opened the editor right after a zoom, and the timeline, which now draws
itself sharp 150 ms after a zoom, was drawn in the middle of it. With a pause after
the zoom the old and the new Flow UI, measured in turn, take the same time: 234 and
219 ms with 500 notes, 1,967 and 1,893 ms with 32,000 (middle of four runs).

## Waiting while playing

With many tracks playing, a command sometimes waited for seconds, although the
audio did not drop out. Fixed on 2026-12-29 after the measurement above; the
rows for 96 tracks and more in "Flow UI" are measured with the fix:

| Song | longest wait before the fix, ms | with the fix |
|---|---|---|
| Flow UI, 96 instrument tracks, fader | 1,500–2,000 | 114–158 |
| 64 tracks, buffer 128, `position` | 486–1,132 | 70–89 |
| all own plugins, 160 modules, `position` | 1,298 | 267 |
| all own plugins, 200 modules, `position` | 5,837 | 12 |

There were two causes, both on the main thread:

- Right after Play the engine asked for the automation mode of every parameter,
  and each question searched the whole song: 3.5 s with 96 tracks.
- Every command saves the song, and every save made the engine rebuild the whole
  audio graph as soon as the song had a 4OSC, twice per fader move.

## Whole songs

One copy: drums, bass, pad, vocal and a warped loop with 12 modules (instruments and effects); one
shared reverb, one LFO and a limiter on the master for the song.

Buffer 512:

| Copies | tracks | modules | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms | render 30 s, ms |
|---|---|---|---|---|---|---|---|---|---|
| 1 | 5 | 14 | 22.5 | 0 | 3 (14) | 1 | 6 (20) | 431 | 4,368 |
| 3 | 15 | 38 | 26.1 | 0 | 6 (61) | 1 (33) | 8 (252) | 486 | 7,208 |
| 6 | 30 | 74 | 30.7 | 0 | 9 (326) | 1 (259) | 18 (1,636) | 599 (1,109) | 11,933 |
| 9 | 45 | 110 | 35.4 | 0 | 13 (921) | 2 (795) | 31 (5,010) | 726 (2,259) | 16,962 |
| 12 | 60 | 146 | 39.2 | 0 | 20 (2,140) | 2 (2,051) | 50 (12,050) | 900 (4,556) | 24,656 |
| 16 | 80 | 194 | 48.9 | 0 | 37 | 3 | 87 | 1,197 | 36,751 |

Buffer 64:

| Copies | tracks | modules | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms | render 30 s, ms |
|---|---|---|---|---|---|---|---|---|---|
| 1 | 5 | 14 | 46.4 | 0 | 4 (15) | 1 | 4 (28) | 444 | 4,313 |
| 3 | 15 | 38 | 54.3 | 0 | 7 (66) | 1 (37) | 10 (300) | 512 | 6,720 |
| 6 | 30 | 74 | 69.8 | 0 | 12 (389) | 2 (301) | 24 (2,064) | 632 (1,140) | 12,273 |
| 9 | 45 | 110 | 82.5 | 0 (1) | 23 (1,321) | 3 (1,145) | 56 (7,292) | 823 (2,453) | 17,523 |
| 12 | 60 | 146 | 104.2 | 96 | 36 | 3 | 92 | 1,135 | 25,404 |

Repeat: `python3 mix.py songs`.

## Actions by number of modules

| Modules / tracks | `state`, ms | `levels`, ms | fader while playing, ms | insert effect while playing, ms | undo, ms | switch node, ms | open, ms |
|---|---|---|---|---|---|---|---|
| 16 / 4 | 4 (21) | 1 | 2 (13) | 4 (16) | 18 | 16 | 6 |
| 32 / 8 | 4 (75) | 1 (9) | 3 (25) | 5 (26) | 30 (45) | 24 (43) | 12 (29) |
| 64 / 16 | 8 (471) | 1 (76) | 3 (124) | 7 (100) | 47 (186) | 46 (177) | 21 (161) |
| 96 / 24 | 13 (1,539) | 2 (267) | 5 (322) | 10 (330) | 68 (601) | 65 (573) | 31 (533) |
| 128 / 32 | 24 (3,189) | 4 (620) | 8 (695) | 18 (1,723) | 103 (1,241) | 90 (1,273) | 44 (1,201) |
| 192 / 48 | 34 | 3 | 13 | 25 | 162 | 146 | 82 |
| 256 / 64 | 52 | 9 | 14 | 45 | 237 | 229 | 125 |
| 312 / 78 | 66 | 4 | 19 | – | 324 | 294 | 182 |

Repeat: `python3 modules.py`.

## Tracks

Audio tracks without effects:

| Tracks | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms |
|---|---|---|---|---|---|---|
| 16 | 6.8 | 0 | 3 (12) | 1 | 5 (18) | 22 |
| 64 | 7.3 | 0 | 3 (91) | 2 (78) | 11 (445) | 42 (186) |
| 128 | 12.0 | 0 | 6 (566) | 3 (559) | 26 (2,812) | 128 (1,158) |
| 256 | 20.2 | 0 | 16 (4,368) | 5 (4,407) | 85 | 679 (9,394) |
| 384 | 28.4 | 0 | 29 | 6 | 150 | 2,052 |

Tracks with a warped clip (stretched while playing):

| Tracks | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms |
|---|---|---|---|---|---|---|
| 8 | 26.2 | 0 | 2 (8) | 1 | 4 | 17 |
| 16 | 28.5 | 0 | 3 (11) | 1 | 5 (20) | 22 |
| 32 | 41.5 | 0 | 2 (25) | 1 (13) | 12 (81) | 31 (52) |
| 64 | 71.8 | 0 | 4 (93) | 2 (85) | 24 (437) | 56 (214) |
| 128 | 97.3 | 152 | 8 (590) | 3 (566) | 55 (2,799) | 165 (1,238) |

Tracks with a stretched clip:

| Tracks | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms |
|---|---|---|---|---|---|---|
| 16 | 26.9 | 0 | 2 (11) | 1 | 4 (18) | 20 |
| 64 | 67.6 | 0 | 5 (101) | 2 (93) | 12 (427) | 54 (223) |
| 128 | 98.4 | 152 | 6 (571) | 3 (544) | 30 (2,772) | 155 (1,207) |

The engine allows 400 tracks in a project, and every module counts as one:
393 empty tracks fit, or 60 tracks with 273 modules. The next one is refused with
an error.

Repeat: `python3 series.py audio_tracks warped_tracks stretched_tracks`.

## Buffer size

Audio load of tracks with 4OSC (four notes), equaliser and compressor:

| Buffer | 4 tracks | 8 tracks | 16 tracks | 32 tracks | 48 tracks | 64 tracks | 96 tracks |
|---|---|---|---|---|---|---|---|
| 32 | 32.1 | 37.4 | 50.0 | 96.8 (75.5), dropouts | – | – | – |
| 64 | 22.0 | 24.7 | 37.6 | 59.6 (47.8) | 79.6 | 106.5, dropouts | – |
| 128 | 17.6 | 21.0 | 23.5 | 36.7 (30.4) | 49.8 | 67.0 | 102.3, dropouts |
| 256 | 15.0 | 15.5 | 18.4 | 30.5 (18.4) | 42.6 | 47.9 | 68.3 |
| 512 | 11.2 | 13.2 | 13.9 | 21.6 (10.6) | 28.2 | 33.3 | 50.7 |
| 1024 | 9.0 | 9.6 | 10.0 | 16.0 (7.4) | 21.1 | 25.3 | 39.4 |

The low old values at 32 tracks: see "What got slower".

Repeat: `python3 series.py buffer_32 buffer_64 …`.

## Clips and notes

Audio clips on 8 tracks:

| Clips | add one, ms | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms |
|---|---|---|---|---|---|---|---|
| 80 | 2.5 (8.2) | 6.0 | 0 | 5 (13) | 1 | 7 | 26 |
| 320 | 6.4 (12.8) | 6.3 | 0 | 12 (32) | 1 | 18 (23) | 63 |
| 1,280 | 26.4 (47.3) | 6.5 | 0 | 54 (146) | 2 | 92 | 233 |
| 2,560 | 58.7 (82.9) | 6.8 | 0 | 123 (259) | 2 | 278 | 514 |
| 5,120 | 130.5 | 9.3 | 0 | 336 | 5 | 876 | 1,200 |

MIDI clips on 8 tracks:

| Clips | add one, ms | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms |
|---|---|---|---|---|---|---|---|
| 80 | 3.1 (10.1) | 8.7 | 0 | 7 (18) | 1 | 4 (20) | 103 |
| 320 | 5.3 (13.2) | 9.1 | 0 | 11 (34) | 1 | 9 (23) | 128 |
| 1,280 | 16.7 (39.7) | 9.4 | 0 | 32 (108) | 2 | 32 (50) | 262 |
| 2,560 | 34.4 (60.4) | 11.0 | 0 | 65 (184) | 2 | 118 | 457 |
| 5,120 | 66.3 | 13.2 | 0 | 146 | 2 | 444 | 849 |

10,240 audio clips on 8 tracks, measured once: adding one takes 0.33 s, a fader
0.8 s, an undo 3 s, the audio load is 13 %.

A track holds 1,500 clips, the next one is an error. Notes in one clip:

| Notes | `setMidiNotes`, ms | `editNotes`, ms | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms |
|---|---|---|---|---|---|---|---|---|
| 1,000 | 29 (45) | 16 (29) | 10.3 | 0 | 2 (20) | 1 | 2 | 37 |
| 4,000 | 105 (151) | 52 (83) | 21.4 | 0 | 5 (42) | 1 | 3 | 88 |
| 16,000 | 681 (1,200) | 318 (449) | 37.4 | 0 | 8 (157) | 1 | 5 | 283 |
| 64,000 | 13,370 (34,568) | 1,101 | 44.9 | 0 | 18 (538) | 1 | 4 | 1,102 |

Repeat: `python3 series.py audio_clips midi_clips notes_in_a_clip`.

## Length of the song

| Minutes | render, ms | times real time | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms |
|---|---|---|---|---|---|---|---|---|
| 4 | 3,110 | 77.2 (64.3) | 6.0 | 0 | 3 (10) | 1 | 5 (13) | 21 |
| 16 | 11,667 | 82.3 | 6.1 | 0 | 5 (22) | 1 | 16 (21) | 59 |
| 60 | 46,042 | 78.2 | 6.1 | 0 | 11 (58) | 2 | 66 | 162 (134) |

Repeat: `python3 series.py song_minutes`.

## Effects in a row, groups, sends, sidechains

A row of effects runs on one core:

| Effects in a row | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms |
|---|---|---|---|---|---|---|
| 8 | 8.0 | 0 | 2 (10) | 1 | 2 (6) | 18 |
| 32 | 15.7 | 0 | 5 (17) | 1 | 4 (34) | 32 |
| 64 | 22.2 | 0 | 6 (37) | 1 (8) | 9 (131) | 58 |
| 128 | 35.4 | 0 | 10 (107) | 1 (29) | 13 (560) | 90 (204) |
| 256 | 67.9 | 0 | 23 | 2 | 43 | 181 |
| 384 | 90.4 | 0 | 47 | 2 | 92 | 323 |

| Groups | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms |
|---|---|---|---|---|---|---|
| 8 | 6.2 | 0 | 2 (10) | 1 | 4 (18) | 16 (21) |
| 32 | 8.6 | 0 | 5 (87) | 2 (75) | 10 (520) | 36 (205) |
| 64 | 12.1 (43.9) | 0 (255) | 7 (599) | 3 (578) | 30 (3,811) | 89 (1,464) |
| 128 | 16.3 | 0 | 19 | 4 | 119 | 241 |

| Sends | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms |
|---|---|---|---|---|---|---|
| 16 | 8.5 | 0 | 2 (12) | 1 | 4 (29) | 18 (23) |
| 64 | 9.6 | 0 | 6 (17) | 4 | 5 (30) | 30 |
| 128 | 9.9 | 0 | 6 (22) | 1 (6) | 7 (46) | 32 (48) |
| 256 | 10.8 | 0 | 11 (33) | 1 (10) | 9 (94) | 49 (67) |
| 1,024 | 19.8 | 0 | 32 | 2 | 39 | 155 |

| Sidechains | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms |
|---|---|---|---|---|---|---|
| 8 | 7.6 | 0 | 3 (13) | 1 (4) | 3 (21) | 18 (28) |
| 32 | 10.9 | 0 | 8 (82) | 2 (53) | 10 (354) | 59 (183) |
| 64 | 16.6 | 0 (7) | 12 (447) | 3 (405) | 23 (2,292) | 127 (1,109) |
| 128 | 30.4 | 0 | 32 | 3 | 72 | 369 |

On 2026-12-28, 64 groups and 64 sidechains dropped out while a long command ran.
Now 18 windows with and without polling the levels have no dropout. 391 sends
from one track work, then the song has its 400 tracks.

Repeat: `python3 series.py chain_length groups sends sidechains`, `python3 polls.py`.

## LFOs and automation

| LFOs | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms |
|---|---|---|---|---|---|---|
| 16 | 20.4 | 0 | 2 (9) | 1 | 2 (5) | 20 |
| 64 | 20.8 | 0 | 5 (17) | 1 | 5 (21) | 42 |
| 128 | 35.6 | 0 | 9 (33) | 1 (7) | 15 (83) | 58 (103) |
| 256 | 58.8 | 0 | 16 (109) | 1 (52) | 34 (426) | 179 (301) |
| 512 | 84.4 | 0 | 38 | 2 | 99 | 334 |
| 1,024 | 63.9 | 140 | 97 | 4 | 501 | 698 |

| Curves | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms |
|---|---|---|---|---|---|---|
| 16 | 11.0 | 0 | 10 (24) | 1 | 6 (10) | 44 |
| 64 | 20.7 | 0 | 39 (73) | 1 | 21 (49) | 107 |
| 128 | 34.1 | 0 | 80 (154) | 1 (8) | 43 (127) | 219 |
| 256 | 55.7 | 0 | 202 (419) | 1 (54) | 85 (536) | 442 (645) |
| 512 | 65.3 | 0 | 455 | 2 | 188 | 940 |
| 1,024 | 23.7 | 161 | 879 | 2 | 416 | 2,261 |

| Points | `setAutomation`, ms | audio load, % | dropouts | fader, ms | `levels`, ms | `state`, ms | undo, ms |
|---|---|---|---|---|---|---|---|
| 100 | 4 (9) | 5.7 | 0 | 2 (8) | 1 | 2 | 14 |
| 1,000 | 22 (30) | 5.9 | 0 | 9 (18) | 1 | 6 (9) | 31 |
| 10,000 | 190 | 5.3 | 0 | 71 (134) | 1 | 41 (72) | 198 |
| 50,000 | 892 | 5.7 (4.6) | 0 | 326 (620) | 1 | 242 (336) | 950 |
| 200,000 | 3,630 | 5.8 | 0 | 1,309 | 1 | 817 | 3,647 |

Repeat: `python3 series.py lfos automation_curves automation_points`.

## Song tree, undo, open projects

| Nodes | branch and edit, ms | `treeState`, ms | to the seed, ms | to the last, ms | disk, MB |
|---|---|---|---|---|---|
| 20 | 10 (15) | 2 | 7 | 7 | 0.2 |
| 100 | 12 (18) | 7 | 9 | 9 (12) | 0.8 |
| 300 | 20 (28) | 18 | 14 | 18 | 2.5 |
| 1,000 | 46 | 58 | 29 | 36 | 8.3 |

The same number of nodes side by side takes the same time. Undo goes back
about 50 steps. 24 small open projects: 11 ms to switch, no more audio load.

Repeat: `python3 series.py tree_deep tree_wide undo_steps open_projects`.

## Render, freeze, stems

30 s, tracks with 4OSC, equaliser and compressor:

| Tracks | render, ms | freeze one track, ms | stems, ms | stems, times real time |
|---|---|---|---|---|
| 4 | 2,175 | 1,953 | 6,348 | 4.73 |
| 16 | 4,654 | 4,178 | 57,856 | 0.52 |

Repeat: `python3 series.py render`.

## Recording

| Tracks | start, ms | stop, ms | complete takes | audio load, % | dropouts |
|---|---|---|---|---|---|
| 4 | 20 | 26 | 4 | 3.3 (2.6) | 0 |
| 8 | 16 (12) | 38 | 8 | 2.9 | 0 |
| 13 | 23 | 54 (13) | 13 (0) | 3.8 (3.1) | 0 |
| 14 | 21 | 57 | 14 | 3.5 | 0 |
| 32 | 61 | 126 | 32 | 5.0 | 0 |
| 64 | 313 | 258 | 64 | 7.9 | 0 |
| 128 | 1,946 | 567 | 128 | 13.4 | 0 |

All tracks record the same input (one run per size). Three takes in a row on 13,
32 and 64 tracks are all complete, and other commands wait at most 31 ms while
the takes are rated. The start gets slower with every take: 64 tracks 0.3, 0.7
and 1.2 s. 256 tracks are refused with an error (400 tracks in a song). Several
inputs and a real audio interface are not measured.

Repeat: `python3 series.py record_tracks`.

## API

| Clients | `position` per s | p99, ms | `treeState` per s | p99, ms |
|---|---|---|---|---|
| 1 | 1,381 | 1.1 | 1,012 | 1.5 |
| 8 | 2,978 (2,321) | 4.9 (6.2) | 2,314 | 6.0 |
| 32 | 3,077 (2,309) | 21.1 (29.6) | 2,255 | 28.4 |
| 128 | 2,601 | 96.3 (356.7) | 2,045 | 128.3 |

A batch takes at most 200 commands, about 5 ms per fader move. An MCP client
uses the same API; the MCP server itself was not measured.

Repeat: `python3 series.py api_clients batch_size`.

## Flow UI

Headless Chromium at 1920 × 1080 without a graphics card: frame rates on a
real screen can be higher. The waiting times come from unidaw itself.

| Instrument tracks | page ready, ms | frames/s, zoom | frames/s, scroll | frames/s, playing | zoom step, ms | fader while playing, ms |
|---|---|---|---|---|---|---|
| 4 | 542 | 55 | 60 | 60 | 21 | 18 |
| 16 | 568 (1,077) | 48 (27) | 60 | 60 | 23 (62) | 18 (105) |
| 32 | 588 (3,551) | 41 (17) | 60 (43) | 60 | 25 (116) | 34 (4,700) |
| 48 | 675 (10,025) | 39 (9) | 59 | 60 | 30 (295) | 48 (10,801) |
| 64 | 930 | 37 | 59 | 53 | 31 | 107 |
| 80 | 1,058 | 35 | 56 | 54 | 35 | 111 |
| 96 | 1,163 | 35 | 55 | 39 | 35 | 156 |
| 128 | 1,945 | 32 | 52 | 32 | 49 | 161 |
| 160 | 2,486 | 25 | 46 | 27 | 132 | 267 |

| MIDI clips | page ready, ms | frames/s, zoom | frames/s, scroll | frames/s, playing | zoom step, ms | fader while playing, ms |
|---|---|---|---|---|---|---|
| 80 | 580 | 56 (46) | 60 | 60 | 20 (27) | 16 |
| 320 | 601 (800) | 50 (31) | 59 | 60 | 34 (77) | 18 (37) |
| 1,280 | 783 (2,062) | 30 (10) | 55 | 60 (34) | 48 (235) | 54 (128) |
| 2,560 | 1,054 (4,193) | 18 (4) | 37 (47) | 44 (8) | 117 (529) | 147 (265) |
| 5,120 | 1,969 | 14 | 22 | 26 | 183 | 274 |

| Audio clips | page ready, ms | frames/s, zoom | frames/s, scroll | frames/s, playing | zoom step, ms | fader while playing, ms |
|---|---|---|---|---|---|---|
| 80 | 544 | 55 | 60 | 60 | 24 | 9 (19) |
| 320 | 580 (995) | 47 (25) | 59 | 60 | 19 (98) | 18 (48) |
| 1,280 | 846 (2,217) | 30 (10) | 52 | 60 (33) | 48 (279) | 97 (153) |
| 2,560 | 1,366 | 15 | 35 | 42 | 110 | 233 |

| Notes in a clip | page ready, ms | frames/s, zoom | frames/s, scroll | frames/s, playing | zoom step, ms | fader while playing, ms |
|---|---|---|---|---|---|---|
| 500 | 477 | 57 | 60 | 60 | 18 (30) | 7 (16) |
| 2,000 | 516 | 58 (45) | 60 | 60 | 19 (54) | 18 (54) |
| 8,000 | 518 | 52 (24) | 60 | 34 | 23 (153) | 110 (161) |
| 32,000 | 484 | 37 (8) | 60 | 9 | 38 (585) | 332 (553) |

| Tree nodes | page ready, ms | frames/s, zoom | frames/s, scroll | frames/s, playing | zoom step, ms | fader while playing, ms |
|---|---|---|---|---|---|---|
| 20 | 551 | 59 | 60 | 60 | 19 | 7 (16) |
| 100 | 638 | 55 | 60 | 60 | 18 | 8 (17) |
| 300 | 1,032 | 56 | 60 | 60 | 18 | 20 |
| 1,000 | 1,994 | 55 | 60 | 60 | 20 | 53 |

| Open panels | page ready, ms | frames/s, zoom | frames/s, scroll | frames/s, playing | zoom step, ms | fader while playing, ms |
|---|---|---|---|---|---|---|
| 1 | 592 (1,031) | 51 (40) | 60 | 60 | 21 | 16 (97) |
| 6 | 561 (900) | 53 (42) | 60 | 60 | 18 (29) | 17 (135) |
| 16 | 575 (869) | 52 (42) | 60 | 60 | 19 | 16 (101) |

No request of the browser failed in any size. On 2026-12-28 it refused some from 48
tracks (572) and with 2,560 MIDI clips (1,363), and with 64 tracks the page
stayed empty. In the last table some of the panels were tabs behind each other.

Repeat: `python3 ui.py`.

## Analyses and AI jobs

Up to 60 s of audio the answer
is direct and everything else waits for it; over that the analysis is a job.
`analyze own song` measures a song in the project, which is rendered first.

Seconds, by length of the file:

| Analysis | 1 min | 4 min | 12 min | 60 min |
|---|---|---|---|---|
| `analyze` | 0.88 | 3.82 | 10.54 | 53.38 |
| `detectTempo` | 0.29 | 1.41 | 3.71 | 17.66 |
| `detectKey` | 0.29 | 1.41 | 3.43 | 17.31 |
| `analyzeStructure` | 0.3 | 1.31 | 3.62 | 17.37 |
| `analyzeHarmony` | 0.3 | 1.32 | 3.64 | 17.49 |
| `describeDrums` | 1.14 | 4.73 | 13.57 | 62.17 |
| `extractGroove` | 1.15 | 4.72 | 12.54 | 60.71 |
| `audioToMidi` | 1.16 | 4.93 (6.7) | 13.76 (32.59) | 70.47 (531.51) |
| `findRepeats` | 0.29 | 1.31 | 3.51 | 17.67 |
| `findClicks` | 1.48 | 6.22 | 17.67 | refused |
| `analyzePitch` | 2.42 | 9.76 | 28.78 (44.61) | 141.78 (597.03) |
| `analyze own song` | 3.19 | 10.53 | 28.44 | – |
| `separateStems 4` | 202.74 | 885.38 | – | – |
| `separateStems 6` | 726.81 | refused | – | – |
| `separateStems drumKit` | 12.31 | 34.58 | – | – |

The longest wait of another command meanwhile, ms:

| Analysis | 1 min | 4 min | 12 min | 60 min |
|---|---|---|---|---|
| `analyze` | 679 | 2 (3,726) | 2 (10,166) | 5 (48,900) |
| `detectTempo` | 295 (95) | 2 (1,244) | 2 (3,385) | 5 (15,445) |
| `detectKey` | 93 | 2 (1,202) | 2 (3,293) | 5 (16,308) |
| `analyzeStructure` | 95 (305) | 2 (1,206) | 2 (3,555) | 5 (15,223) |
| `analyzeHarmony` | 301 (103) | 2 (1,033) | 3 (3,046) | 5 (15,943) |
| `describeDrums` | 1,143 | 2 (4,487) | 6 (12,385) | 6 (60,892) |
| `extractGroove` | 949 | 3 (4,294) | 5 (12,045) | 6 (61,009) |
| `audioToMidi` | 967 (1,260) | 2 (6,698) | 13 (32,586) | 6 (531,500) |
| `findRepeats` | 286 (97) | 4 (1,136) | 2 (3,357) | 5 (15,320) |
| `findClicks` | 1,481 | 6 (5,809) | 5 (16,282) | refused |
| `analyzePitch` | 2,424 | 6 (11,287) | 6 (44,405) | 70 (596,833) |
| `analyze own song` | 220 | 321 | 277 | – |
| `separateStems 4` | 50 (384) | 111 (46) | – | – |
| `separateStems 6` | 67 (87) | refused | – | – |
| `separateStems drumKit` | 13 (27) | 116 (13) | – | – |

The own song waits a little at the start, while its copy loads. That gets
longer with every external plugin in the song.

Highest RAM of unidaw meanwhile, MB (without brackets: on 2026-12-28 it was read
too late and came out too low). With 1 minute the answer is direct and the RAM
cannot be read meanwhile, so that column is too low:

| Analysis | 1 min | 4 min | 12 min | 60 min |
|---|---|---|---|---|
| `analyze` | 12 | 13 | 14 | 18 |
| `detectTempo` | 11 | 33 | 76 | 339 |
| `detectKey` | 12 | 33 | 76 | 340 |
| `analyzeStructure` | 11 | 33 | 76 | 339 |
| `analyzeHarmony` | 11 | 33 | 76 | 340 |
| `describeDrums` | 11 | 167 | 479 | 2,358 |
| `extractGroove` | 11 | 167 | 479 | 2,359 |
| `audioToMidi` | 47 | 88 | 198 | 1,108 |
| `findRepeats` | 11 | 33 | 76 | 340 |
| `findClicks` | 21 | 133 | 379 | refused |
| `analyzePitch` | 52 | 124 | 241 | 1,248 |
| `analyze own song` | 43 | 51 | 74 | – |
| `separateStems 4` | 4,832 | 5,184 | – | – |
| `separateStems 6` | 7,824 | refused | – | – |
| `separateStems drumKit` | 535 | 1,443 | – | – |

`describeDrums` and `extractGroove` were measured again on 2026-12-30: they need
about 40 MB per minute of audio, most of it the audio itself. Until then they kept
the spectra of the whole file, 210 MB per minute, 12.5 GB for an hour.

Six stems take at most 60 s of audio per call; more is refused with a clear
message. `findClicks` takes files up to 30 minutes.

Repeat: `python3 analysis.py`.

## Own plugins

How many instances play without a dropout; the test ends at 128. Effects sit
four in a row on an audio track, instruments play four notes each on their own
track. Only Guise was measured again on 2026-12-29: no other own plugin has changed
since. A row runs on one core, so with buffer 64 more instances fit when they
are spread over tracks. CPU at about 64 instances.

| Plugin | Instances, buffer 512 | Instances, buffer 64 | CPU each, % of a core | RAM each, MB |
|---|---|---|---|---|
| Blast Furnace | 128 or more | 92 | 9.8 | 0.5 |
| Broadsheet | 100 | 20 | 13.3 | 1.82 |
| Clangor | 128 or more | 128 or more | 4.4 | 0.56 |
| Crest Clipper | 128 or more | 128 or more | 3.8 | 0.5 |
| Eddy | 128 or more | 88 | 8.2 | 0.56 |
| Ember | 128 or more | 104 | 6.6 | 0.5 |
| Encore | 128 or more | 92 | 7.3 | 4.47 |
| Flank | 128 or more | 128 or more | 3.8 | 0.56 |
| Furnace | 128 or more | 92 | 10.6 | 0.5 |
| Girder | 128 or more | 128 or more | 1.7 | 0.45 |
| Gravel | 128 or more | 128 or more | 3.9 | 0.52 |
| Guise | 128 or more | 96 (0) | 7.6 | 1.72 |
| Hearth | 88 | 12 | 15.3 | 0 |
| Hit Shaper | 128 or more | 128 or more | 2.4 | 0.52 |
| Limiter | 128 or more | 128 or more | 4.0 | 0.5 |
| Oxbow | 92 | 12 | 13.7 | 1.53 |
| Prowl | 128 or more | 96 | 6.2 | 0.55 |
| Refrain | 128 or more | 80 | 8.1 | 32.5 |
| Relay | 128 or more | 100 | 7.4 | 0.77 |
| Ripple | 128 or more | 100 | 5.6 | 0.53 |
| Rotunda | 128 or more | 128 or more | 3.1 | 3.98 |
| Saturator | 112 | 20 | 13.0 | 0.52 |
| Shard | 128 or more | 128 or more | 2.0 | 9.28 |
| Sheen | 128 or more | 40 | 9.2 | 1.34 |
| Skein | 128 or more | 104 | 6.4 | 1.03 |
| Split Flank | 128 or more | 128 or more | 3.9 | 0.61 |
| Stairwell | 128 or more | 128 or more | 2.4 | 8.42 |
| Sway | 128 or more | 128 or more | 5.1 | 0.55 |
| Tone Drive | 128 or more | 128 or more | 4.9 | 0.62 |
| Twin Prowl | 128 or more | 104 | 6.2 | 0.58 |

| Plugin | Instances, buffer 512 | Instances, buffer 64 | CPU each, % of a core | RAM each, MB |
|---|---|---|---|---|
| Clatter | 128 or more | 128 or more | 3.2 | 1.46 |
| External MIDI | 128 or more | 128 or more | 1.1 | 0.56 |
| Filigree | 128 or more | 66 | 8.1 | 0.96 |
| Marquetry | 128 or more | 94 | 5.7 | 0.84 |
| Pergola | 128 or more | 65 | 8.1 | 5.71 |
| Pergola with Facet | 105 | 60 | 9.3 | 5.71 |
| Pergola with Fulcrum | 128 or more | 67 | 6.9 | 5.7 |
| Pergola with Junction | 128 or more | 74 | 5.8 | 5.7 |
| Pergola with Skim | 105 | 57 | 9.8 | 5.71 |
| Pergola with Tally | 128 or more | 62 | 8.7 | 5.71 |
| Pergola with Terrace | 128 or more | 78 | 5.6 | 5.71 |
| Pergola with Thistle | 128 or more | 67 | 7.8 | 5.71 |
| Pergola with Twine | 107 | 57 | 9.8 | 5.71 |
| Pergola with Yoke | 128 or more | 62 | 8.8 | 5.71 |
| Rung | 128 or more | 110 | 5.5 | 0.54 |
| Scree | 101 | 62 | 10.4 | 0.93 |
| Sinew | 128 or more | 82 | 5.0 | 4.96 |
| Tracery | 128 or more | 95 | 5.2 | 1.05 |
| Trellis | 128 or more | 92 | 6.5 | 0.86 |

Pergola is measured with its first patch and with each other module in its
place. Clatter plays short hits only, External MIDI makes no sound itself.

All 40 at once, each copy with every plugin one time:

| Copies | buffer | modules | audio load, % | dropouts | CPU, cores | RAM, MB |
|---|---|---|---|---|---|---|
| 1 | 512 | 40 | 37.0 | 0 | 1.87 | 196 |
| 2 | 512 | 80 | 43.7 | 0 | 3.52 | 278 |
| 3 | 512 | 120 | 53.3 | 0 | 5.12 (6.95) | 391 |
| 4 | 512 | 160 | 69.1 | 0 | 6.85 (9.99) | 485 |
| 5 | 512 | 200 | 88.9 | 0 | 11.96 | 593 |
| 6 | 512 | 240 | 100.4 | 149 | 9.85 | 724 |
| 1 | 64 | 40 | 64.0 (101.8) | 0 (252) | 3.28 | 188 |
| 2 | 64 | 80 | 85.0 | 0 | 6.74 | 253 |
| 3 | 64 | 120 | 104.3 | 1,547 | 6.27 | 354 |

With buffer 64 two copies play clean, three drop out. On 2026-12-28 one copy
already dropped out, because of Guise.

Repeat: `python3 plugins.py [name]`, `python3 mix.py own`.

## Not measured

- Own plugins except Guise one by one (values of 2026-12-28).
- Plugins of other makers and those that come with the Tracktion Engine, one
  by one. 4OSC, equaliser, compressor and a few more are part of the songs
  above.
- More than 128 instances of a plugin, CPU per single voice (too small to
  measure reliably), other parameter settings than the defaults.
- Stem separation of files longer than 4 minutes, video, the Push 2 and Mackie controllers,
  Ableton Link, OSC, the agent chat, the MCP server itself.
- Other machines, a real audio interface, other sample rates than 48 kHz.
- Feedback loops, playing for hours, a disk that is nearly full.
