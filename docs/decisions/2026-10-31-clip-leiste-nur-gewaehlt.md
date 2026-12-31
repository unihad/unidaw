# Clip bar only on the selected clip, click delayed

- **Status:** implemented (2026-10-31, manual check Flow UI item 2)
- **Date:** 2026-10-31

## Context

Since [I] the button bar of a
clip stays after a click; but it still also appeared on mouse hover
(`.clip:hover .clbtns`). The bar sits inside the clip as soon as the clip
is wider than the bar plus 30 px — for a 3.56 s clip from ~84 px/s. Then
it covers almost the whole clip (180 of 299 px width, 24 of 31 px
height).

Manual check: a double click in "Crash 2" set no warp marker. When
reproducing, the double click hit a button: "→ MIDI" started twice,
another attempt renders three times. For MIDI clips the same applies to
the double click into the piano roll (reproduction run stil-1
#4062/#4155: Q and ⧉).

## Decision

- The bar only appears on the selected clip, no longer on hover.
- A click on a clip selects it delayed by ≈ 0.26 s (as for sections): if
  a second click comes, it is a double click, and the bar does not appear
  at all.
- Rejected: keep hover and put the bar inside the clip only for clearly
  wider clips — for wide clips the double click could still have hit it.

## Consequences

- A double click on a clip that is not selected always hits the clip
  (warp marker or piano roll).
- Whoever wants a button clicks the clip first; the selection appears a
  quarter second later.
- `docs/ui-checklist.md`, `ui_html` markers, `fehler_check` (check "W")
  and the reproduction driver (waits after the selection click) change
  along; the old path `HOVER_CLIPS=1` in the driver no longer applies.
