# MPE: expression per note, the clip plays MPE when a note carries it

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-05

## Context

MPE (MIDI Polyphonic Expression) gives every note its own MIDI channel,
so pitch bend, pressure and slide (CC 74) act on one note instead of the
whole channel. Expressive instruments (and agents writing film or song
parts) need bends of single notes inside a chord. The Tracktion Engine
already stores expression per note (`PITCHBEND`, `PRESSURE`, `TIMBRE`
children of a `NOTE`, beats from the note start) and plays a clip with
`mpeMode` as MPE in the lower zone (member channels 2–16, pitch bend range
48 semitones). Its built-in 4OSC reads MPE when its `mpe` property is on.

## Decision

- **Expression is part of the note**: notes in `addMidiClip`,
  `setMidiNotes` and `editNotes` (`add` and each edit) take the optional
  fields `bend` (semitones −48..48), `pressure` and `slide` (0..1), each a
  list of points `[{beat, value}]` with beat counted from the note start,
  inside the note. In an edit a field replaces that dimension of the
  matched notes, `[]` clears it. `clipNotes` returns the same fields per
  note. No new op: the expression moves with the note (moveTo, toPitch)
  and the piano roll keeps it when it saves the notes.
- **The clip plays as MPE exactly when one of its notes carries
  expression** (`mpeMode` derived, never set by hand). A clip without
  expression plays as before on one channel.
- **The instrument must read MPE**: 4OSC gets the setting `MPE`
  (`setParameter {plugin, settings: {MPE: true}}`, checkbox in the module
  card). Writing expression into a clip whose track plays a 4OSC without
  MPE gives a warning with that call. Other plugins (VST3, LV2) need MPE
  switched on in the plugin itself; unidaw cannot tell.
- **Flow UI**: notes with expression get an orange border and their bend
  as an orange line over the roll; Shift+drag on a note draws a bend
  ramp from the note start to the pointer (one row = one semitone),
  dragged back to its row clears the bend.
- Pressure and slide are stored, read and sent; whether they change the
  sound is up to the instrument (4OSC: as modulation sources
  "MPE Pressure"/"MPE Timbre" in its mod matrix).

## Consequences

- The value **glides in a straight line between two points**, as the piano
  roll draws it; two points at the same beat are a jump (since 2026-12-26;
  until then playback jumped at every point).
- `exportMidi` writes the expression as an MPE lower zone and `addClip` reads
  such a file back (since 2026-12-26; until then the export wrote the notes
  on one channel without it).
