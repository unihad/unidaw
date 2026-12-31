Pergola — subtractive (virtual analog) synth: a choice of oscillators and filters inside one instrument, joined by cables (`setCable`), with a mod matrix (`setModulation`). Stereo, up to 16 notes, 32 voices with unison.

- Out of the box: Trivet → Weir → Trestle → Step → Amp. `listParameters` shows `patch` {outputs, inputs, cables, idle}; `idle` = modules that are not in use. Their knobs do nothing — first swap or plug them in.
- Another model: `setCable {plugin, swap: 'Trestle', with: 'Thistle'}`. Cables, routes and the knobs both have (Cutoff, Peak, Keys, FM, Return) move along. Oscillators only for oscillators, filters only for filters.
- Oscillators: Trivet = three waves that sweep (0 ramp, 25 triangle, 50 saw, 75 square, 100 thin pulse), sync, FM, noise. Twine = two oscillators with waves to switch on, sync and a crossfade (Mix). Tally = one with a sub oscillator (Low). Yoke = pair with pulse width; Wave 2 Cross joins both. Facet = digital: Swarm (many saws), Wrap, Noise, Echo, Pulse, Ramp, Triangle, two at a time.
- Filters: Trestle = warm ladder, loses bass with Peak. Terrace = clean, no Return. Junction = low 24/12 dB, high, band. Thistle = biting two-pole, keeps the bass. Fulcrum = Tilt from low pass (0) to high pass (100).
- Weir (no resonance) and Skim (with it) are high passes. Step switches the lows behind the filter: Lift +7.7 dB, Open, Low, Mid, High (62, 127, 297 Hz).
- FM of a filter needs both: a cable into `Trestle FM` and the knob up.
- Envelopes 1 and 2 and the LFOs do nothing without a route. Cutoffs span ten octaves: depth 0.1 = one octave. Pulse width: lfo1 on Yoke Width. Vibrato: LFO on Tune (real 0.3 st).
- Env Kind: Charge = classic curve, Overshoot = snappy, Ramp = straight. LFO Sync (4/1 … 1/32, D dotted, T triplet) locks an LFO to the song: Rate and Restart then do nothing, Phase shifts it, the two random waves draw twice per note value. Free = Rate in Hz.
- Two filters in a row: Trestle → Junction → Step. Two oscillators: plug the second one into Weir too.

Recipes: bass = Voice Mode Legato, Glide 60, Trivet Wave 2 75, Pitch 2 -12, Level 2 60, Trestle Cutoff 200, Peak 40, Step Lift, env1 → Trestle Cutoff 0.3, Env Decay 1 260; lead = Twine and Thistle, Cutoff 1400, Peak 35, lfo1 → Tune, LFO Fade 1 600; pad = Yoke and Junction, Wave 1 Pulse, Unison 4, Spread 85, Amp Attack 450, lfo1 → Yoke Width 0.2.
