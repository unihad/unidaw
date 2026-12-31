# A slower tempo cuts off no notes: the section gets longer

- **Status:** valid (with the approval of the PR)
- **Date:** 2026-12-30

## Context

Sections and clips lie in seconds, MIDI notes in beats. A section of 2 bars
at 120 BPM set to 60 kept its 4 seconds, so only one bar fitted into it: 4 of
8 notes fell silent, without a word. The same happened when a section without
its own tempo came behind a slower one (moved, copied) and when inserting or
deleting a section changed what the next one inherits.

## Decision

- **If a slower tempo would cut off a MIDI note, the section gets longer and
  keeps its beats.** Its MIDI clips and the audio clips that follow the tempo
  stay on their beats. This holds for every section op and `treeCompact`, for
  an own or inherited tempo, a ramp and a time signature with longer beats.
- **Everything else stays as it was:** where all notes still fit, and with a
  faster tempo, the section keeps its seconds. Other audio, automation,
  markers and subsections keep their seconds; what comes after the section
  moves right, as when a section is made longer by hand.
- **Dragging the border between two sections:** the part that changes hands
  gets the tempo of its new section. If that is slower and a note would be cut
  off, that section gets longer by the time this part needs; what comes after
  this part (notes, audio, automation) moves right together. Dragged to the
  right, the border therefore ends up behind the drop point, at the same beat.
- **Making a section with a rising ramp longer:** the ramp rises more slowly,
  so its clips get longer and stay on their beats. The given length counts.
- `bars` or `length` sent with the tempo count afterwards: shorter than the
  notes need cuts them, as always.
- **Making a section with a falling ramp shorter:** the ramp falls faster. If
  that would cut off a note, the clips of the section get longer and stay on
  their beats. The given length counts: what lies behind the beats that are
  left is cut off, a clip that begins there goes.
- **Moving:** a section without its own tempo still inherits from the one
  before it, at its new place.
- **Copying:** the copy plays at the tempo and time signature of the original,
  also if that only inherits them; the section behind the copy keeps the ones
  it had.
- The reply names the sections that got longer (`lengthened`), the status line
  of the Flow UI says it.

## Alternatives

- **Always keep the bars on a tempo change:** rejected - a faster tempo would
  shorten the section and cut recordings, and setting the tempo of a song
  built from audio would move everything.
- **Only a warning:** rejected - the notes would still be silent.
- **Let the clip run into the next section:** rejected - it would play over
  the clip that is there.
- **Give a moved section its old tempo:** rejected - an inherited tempo
  follows the order, that is what inheriting means.
