Filigree — FM and phase distortion on the modular engine: four operators, no filter. Stereo, up to 16 notes, 32 voices with unison.

- An operator is a sine at Ratio × the note (0.5, 1 to 16) plus Fine (st), with an envelope of its own (Attack, Decay, Sustain, Release). An operator that reaches Amp is heard (a carrier); one plugged into `Op n PM` only colours the other (a modulator).
- Out of the box: Op 2 → Op 1 PM, Op 4 → Op 3 PM, Op 1 and Op 3 → Amp; Op 3 and Op 4 are at Level 0. The cables are the algorithm: a stack is `setCable` Op 3 → Op 2 PM, Op 4 → Op 3 PM.
- Brightness = Level of the modulator times Index of the operator it is plugged into (rad at Level 100 %). Its envelope is the "filter envelope"; Velocity on it makes hard notes brighter.
- Whole ratios are in tune, Fine on a modulator makes bells. A few cents of Fine on a second carrier beat slowly.
- Bend changes one operator without a modulator (0 = sine): Lean towards a saw, Block a square, Spike a thin pulse (quieter the thinner), Ring a formant that climbs to partial 22, like a resonant filter. Sweep it with a route: env1 on Bend 1.
- Feedback: the operator shakes itself, up to 60 % a soft saw, above it rough.
- Keys (dB per octave from C4) on a modulator: negative = high notes stay mellow. High notes limit Index and Bend by themselves, so nothing folds back.
- Wander is 0 here: the ratios stay locked. Voices, LFOs, envelopes 1 and 2 (without a route they do nothing), routes and MPE as on Trellis.

Recipes: electric piano = Ratio 2 14, Level 2 14, Decay 2 300, Sustain 2 0, Velocity 2 70, Level 3 60, Level 4 35, Amp Decay 2600, Amp Sustain 0; bell = Ratio 2 3, Fine 2 6, Level 2 70, Decay 2 2500, Sustain 2 0, Amp Decay 4000, Amp Sustain 0, Amp Release 3000; pluck bass = Level 2 0, Bend 1 12, env1 → Bend 1 0.6, Env Decay 1 380.
