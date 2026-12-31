Clatter — drum synth: nine synthesized drums in one instrument, on the keys of General MIDI. Stereo, every hit is a one-shot (the length of the note does not matter).

- Keys: Kick 35 36, Snare 38 40, Clap 39, Rim 37, Closed Hat 42 44, Open Hat 46, Tom 41 43 45 47 48 50, Cymbal 49 51 52 53 55 57 59, Bell 56. Other keys are silent, so a melody (C4 and up) gives nothing.
- A drum clip written for the Drum Kit or from `addMidiFromAudio {mode: drums}` plays as it is.
- Tom Tune counts for key 45; the other toms follow the keyboard in semitones. All cymbal keys play the same sound.
- A closed hat cuts the open one. A new hit of a drum cuts its last one; toms and cymbals only on the same key.
- Kick, Snare, Rim, Tom: a sine falls by Sweep (st) onto Tune within Sweep Time; Overtone fades in a triangle above it; Noise with its own Tone and Decay is the click of a kick and the snares of a snare. Clap: Spread is the gap between its bursts. Hats, Cymbal, Bell: Noise fades from metal (0) to noise (100), Tone is the corner of the high pass (Bell: the band).
- Decays are until 40 dB below. Out Velocity: how much soft notes are quieter. Out Drive: soft limit per hit, denser and louder tails.
- Cables: every drum → Out, Filter → Out. One drum through the filter: `setCable {cables: [{from: Snare, to: Out, clear: true}, {from: Snare, to: Filter}]}`. The LFO and the envelope start with every hit and do nothing without a route; with LFO Sync on a note value the LFO follows the song instead.
- Useful routes: midiVelocity → Kick Sweep, midiVelocity → Closed Hat Decay.
- One output for the kit: for an effect on one drum only put a second Clatter on its own track.

Recipes: long sub kick = Kick Tune 42, Kick Decay 1400, Kick Sweep 24, Out Drive 40; tight house kick = Kick Tune 52, Kick Sweep 40, Kick Sweep Time 45, Kick Decay 280; crisp snare = Snare Decay 110, Snare Noise 100, Snare Noise Tone 6500, Snare Noise Decay 160; dusty hats = Closed Hat Noise 80, Closed Hat Tone 4500.
