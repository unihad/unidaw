Tracery — additive synth on the modular engine: up to 128 sines per voice, and every knob works on the list of partials. Stereo, up to 16 notes, 32 voices with unison.

- Out of the box: a saw of 64 partials → Amp. Noise → Filter → Amp stands beside it as breath (Noise Level 0). To send the partials through the filter: `setCable` Partials → Filter, and clear Partials → Amp.
- Spectrum A and B: Saw, Square, Triangle, Flat (all equally loud), Organ, Octaves (1, 2, 4, 8 …), Glass (1, 4, 9, 16 …), Drawn (the knobs Partial 1 to 8). Morph goes from A to B.
- The level does not depend on the shape: Count, Tilt, Comb and the drawn partials change the colour, not the loudness. With Drawn only the ratio of the knobs counts.
- Brightness: Count (how many partials) and Tilt (dB per octave). A "filter envelope" is env1 on Count or Tilt; Count is spread so that the lower half of the knob is 1 to 16.
- Comb takes partials away in waves: Comb Width = partials per wave, Comb Shift moves the gaps. LFO Saw Up on Comb Shift with depth 0.5 from 50 % turns round without a jump.
- Stretch: cents by which every octave of partials is too wide. A few cents = piano string, 80 and more = bell, negative = dense and dark. Scatter gives every partial an offset of its own (same in every render).
- Bloom: time from the key until the last partial is in, octave after octave. Damp: what an octave higher loses more per second — 10 to 40 dB/s for keys, 100 and more for plucks.
- Shimmer: every partial breathes on its own.
- FM needs a cable into `Partials FM` and the knob FM up. The rest (voices, envelopes, LFOs, routes) is as on Trellis.

Recipes: bell = Spectrum A Glass, Stretch 120, Damp 12, Amp Decay 4000, Amp Sustain 0; organ = Organ, Unison 2, Detune 6; evolving pad = Bloom 3000, Shimmer 60, Shimmer Rate 0.5, Unison 3, Amp Attack 400; pluck = Damp 120, Amp Decay 800, Amp Sustain 0.
