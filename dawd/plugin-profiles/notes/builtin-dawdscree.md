Scree — granular synth on the modular engine: every note is a stream of grains, short pieces of a recording with a place, pitch and direction of their own. Stereo, up to 16 notes, 32 voices with unison.

- Source: four recordings that are built in, five seconds each and changing on the way — Choir (oo, oh, ah, eh, ee), Strings (dark, bright, dark), Glass (six strikes), Breath — or Sample: a file of your own, `setPluginFile {plugin, file, start?, length?}` (seconds, at most 60 s are used; the file goes into the project), `clear: true` takes it out. `listParameters` shows it as `sample`.
- Root is the key a Sample was recorded on (MIDI note, 60 = C4); the built-in ones follow the keys by themselves. Keys 0 % = every key plays the recording at its own pitch.
- Position is the place in the recording; it never clicks and is a good target for an LFO, an envelope or the mod wheel. Scan moves it on from the key down: 100 % = the speed of the recording (time stretch: the pitch follows the keys, the speed does not), 0 = frozen, negative = backwards.
- Spray throws the grains around the place (ms). Spray 0 with Scatter 0 buzzes at Density; more of both turns the buzz into a cloud.
- Size and Density: Size x Density = grains at once (120 ms x 30 Hz = 3.6). Below 1 single drops are heard; above 20 Density gives way. The level stays about the same.
- Smooth 100 % = soft grains, 0 % = hard edges. Skew -100 % = plucked grains, 100 % = they swell.
- Pitch Spread detunes grain by grain, Octaves lets that share of them play an octave up, Reverse that share backwards.
- Out of the box: Grains, Sub (an oscillator an octave down, level 0) and Noise (level 0) → Filter (open) → Amp. Unison 2 with Spread 80 is the width: two voices per note, each with its own grains; Unison 1 = mono and half the CPU.
- Voices, envelopes, LFOs, routes and cables are as on Trellis.

Recipes: frozen choir pad = Source Choir, Position 40, Size 250, Density 20, Spray 120, Amp Attack 500, Amp Release 1500, lfo1 → Position 0.2; glass rain = Source Glass, Size 60, Density 14, Scatter 90, Spray 900, Skew -85, Octaves 35; slow-motion sample = Source Sample, Scan 25, Spray 20, Size 150, Density 30; buzzing lead = Spray 0, Scatter 0, Size 15, Density 110, Unison 1.
