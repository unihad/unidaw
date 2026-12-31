Sinew — physical modeling on the modular engine: a strike or a breath sets a string, a tube or a skin in motion. Mono per voice (Spread with Unison makes it wide), up to 16 notes, 32 voices with unison.

- Two ways to excite: Strike is a short push per note (a pick, a mallet), Breath a steady one (a bow on String and Membrane, a mouth on Tube). Out of the box only Strike is up (Breath Level 0); Body 2 is at Level 0.
- Strike Hardness: low = soft mallet, dark; high = pick, bright. Grit mixes in noise with Length (ms): scrapes, brushes. Velocity makes soft notes quieter and duller.
- Model (text): String, Tube, Membrane. Place = where it is struck, bowed or heard: 0 % at the end (thin, nasal), 100 % in the middle (String: hollow, only odd partials; Membrane: round).
- Shape depends on Model: String 0 = flexible, 100 % = stiff (bars, bells); Tube 0 = cylinder (odd partials, clarinet-like), 100 % = cone (all partials); Membrane 0 = drum skin, 100 % = metal plate.
- Decay (ms) is the time until the lowest partial is 40 dB down, at every pitch. Damping (%) shortens the high partials only: nylon and felt high, steel low. With Breath the note holds as long as the key.
- Grip (%) is for Breath: how hard the bow presses or the reed closes. On String low values whistle on a partial, from 50 % the full tone (from about 75 % on the lowest notes).
- Breath is louder than Strike: with chords start at Breath Level 25 %. Breath Attack is the bow stroke, Noise the air. Low bowed notes need up to half a second to speak.
- Two bodies: a cable Body 1 → Body 2 (Level 2 up) lets one ring through the other, e.g. a string on a skin.
- Letting go of the key fades with Amp Release; long = the string rings on. Voices, LFOs, envelopes 1 and 2, routes and MPE as on Trellis. Wander is 0 here, so two bodies stay in tune.

Recipes: nylon pluck = Damping 1 50, Strike Hardness 45; steel string = Damping 1 15, Strike Hardness 75, Decay 1 6000; chime = Shape 1 70, Place 1 100, Decay 1 6000, Damping 1 15; reed = Model 1 Tube, Strike Level 0, Breath Level 50; bowed string = Strike Level 0, Breath Level 40, Breath Attack 150, Grip 1 70, Damping 1 50; tom = Model 1 Membrane, Strike Hardness 30, Decay 1 900; gong = Model 1 Membrane, Shape 1 100, Decay 1 8000.
