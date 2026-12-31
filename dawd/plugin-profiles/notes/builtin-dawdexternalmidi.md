External MIDI — plays a hardware synth: sends the notes and controllers of its track to a MIDI port. It makes no sound itself, so analyze, render, freeze and preview do not hear the device.

- Choose the device with setParameter {settings: {Port}}; the ports are the options of Port in listParameters. Protocol auto uses MIDI 2.0 when the port has it.
- Note expression (bend, pressure, slide) goes as MIDI 2.0 per note on Channel, on a MIDI 1.0 port as MPE on channels 2–16.
- Name the controllers with setControllerNames {track, names: {"74": "Cutoff"}}; setControllers then takes the name.
- Device late or early against the song: Delay (ms) moves its notes back.
- To get the sound into the song, record the audio output of the device on an audio track.
