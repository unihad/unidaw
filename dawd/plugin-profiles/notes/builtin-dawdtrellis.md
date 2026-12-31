Trellis — modular synth: modules inside one instrument, joined by cables (`setCable`) and a mod matrix (`setModulation`). Stereo, up to 16 notes, 32 voices with unison.

- Out of the box: Osc 1 (a saw) → Ladder → Amp. Osc 2, Osc 3 and Noise are plugged into the ladder too, but their levels are 0.
- `listParameters` shows `patch` {outputs, inputs, cables} and `modulation` {sources, targets, routes}. A cable that is not on a way to Amp is silent and costs nothing: the multimode filter needs `X → Filter` and `Filter → Amp`.
- Two cables into one input add up. Level -100 % turns the sound upside down: Osc 1 → Amp plus Ladder → Amp at -100 % leaves roughly what the ladder takes away.
- FM needs both: a cable into `Osc 1 FM` and the knob FM 1 up. Backward cables work (Filter → Osc 1 FM) and are limited; they cost more CPU.
- Envelopes 1 and 2 and the LFOs do nothing without a route. Cutoffs span ten octaves: depth 0.1 = one octave. Filter sweep: env1 on Ladder Cutoff with depth 0.3, then Env Decay 1.
- Vibrato on all oscillators: LFO on Tune (real 0.3 st). Tremolo: LFO on Amp Level.
- LFO Sync (texts: 4/1 … 1/32, D = dotted, T = triplet) sets one turn to a note value: the place in the song is the phase, all notes move together, through tempo changes and ramps; Rate then does nothing. Free = Rate in Hz, new with every key. Wobble in time: LFO Sync 1 1/8, lfo1 → Ladder Cutoff 0.2.
- Mono starts the envelopes with every note, Legato only after a gap. Glide 0 = off; Glide Mode Overlap slides only between tied notes.
- Unison plays that many voices per note: CPU goes up with it.

Recipes: bass = Voice Mode Legato, Glide 80, Wave 2 75, Pitch 2 -12, Level 2 50, Ladder Cutoff 180, Ladder Peak 35, env1 → Ladder Cutoff 0.25; wide pad = Unison 4, Detune 18, Spread 80, Amp Attack 350, lfo1 → Ladder Cutoff 0.1.
