# Subtractive synth: one instrument with all analog models, swapped in place

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-27

## Context

There are five oscillator modules, two high passes and five filters, each
with a character of its own. One synth per model would be ten instruments
that differ in one module; a rack with all of them has 140 knobs.

## Decision

- **One instrument, "Pergola"**, holds every analog model as a module. Out of
  the box one way is plugged: Trivet → Weir → Trestle → Step → Amp.
- **The card shows only the modules in use.** The knobs of the others show as
  soon as they are on a way to Amp. "All parameters" and the API always have
  all of them.
- **A model is changed by a swap**, not by a selector: `setCable {swap, with}`
  (row Swap under Cables) puts another module in the same place. Cables,
  modulation and the knobs both have (Cutoff, Peak, Keys …) move along, in one
  undo step. An oscillator goes only for an oscillator, a filter for a filter.
- With Peak at 0 every filter comes out about as loud as it is fed (within
  3 dB). With Peak up the ladders lose level and the others keep it; that is
  part of their character and stays.

## Consequences

- All combinations, two filters in a row and two oscillators side by side
  work without new code.
- A new analog model is one more slot. It must sit behind the others of its
  kind only in the list; parameters are stored by name.
- Automation curves stay with the knob they were drawn for.
- The LFOs run in Hz and start with the note; they do not follow the tempo.
- Test: `pergola_flow`.
