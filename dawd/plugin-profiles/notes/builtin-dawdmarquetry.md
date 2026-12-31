Marquetry — wavetable synth on the modular engine: two oscillators that move through tables of waves. Stereo, up to 16 notes, 32 voices with unison.

- Out of the box: Wave 1 (Shapes) → Filter (open) → Amp. Wave 2 (Vowels) and Noise are plugged too, at level 0.
- Tables (all computed, all equally loud), Position 0 → 100 %: Shapes sine, triangle, saw, square (at 0, 33, 67, 100) · Pulse square to needle · Stack five saws moving apart · Reset a hard-synced saw, 1 to 9 times the pitch · Steps a sine as 48 to 3 stairs · Fold a sine folded over and over · Twist a sine bent by FM · Whistle a ringing 1 to 40 times the pitch, like a resonant filter · Vowels oo, oh, ah, eh, ee · Glass prime harmonics that climb · Mosaic nine random spectra.
- Movement is the point: route env1 or an LFO to `Position 1`. Depth 1 = the whole table.
- Fan: the voices of a unison stand at different places of the table, up to that far on both sides. Needs Unison 2 or more.
- Warp with Warp Amount: Pinch squeezes the wave around its start, Lean pushes it to one side (adds even harmonics), Sync plays up to 8 waves per cycle with a dip at the seam. Warp Off: Warp Amount does nothing.
- FM needs a cable into `Wave 1 FM` or `Wave 2 FM` (`setCable` Wave 2 → Wave 1 FM) and the knob FM up. Wave 2 may stay at level 0 in the mix only if its cable to Filter is pulled: Level is also the strength of the FM.
- Bright tables (Reset, Pulse, Whistle, Mosaic at the far end) want the Filter down, or the high notes get thin and sharp.

Recipes: talking pad = Vowels, LFO 1 at 0.2 Hz → Position 1 with 0.3, Unison 3, Fan 12, Amp Attack 250; pluck bass = Fold, Position 10, env1 → Position 1 with 0.35, Env Decay 1 260, Mono; sync lead = Shapes at 67, Warp Sync, env1 → Warp Amount 1 with 0.6; bell = Glass, Position 40, Amp Decay 3000, Amp Sustain 0.
