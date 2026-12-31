# Modular synth engine: racks of modules, free cables, only what is heard is computed

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-26

## Context

unidaw gets several kinds of synths (subtractive, wavetable, FM, granular
and more). They need the same voices, mod matrix and way into the UI, and
only differ in their modules. A full voice may cost at most 3 % of one core.

## Decision

- One engine for all of them. An instrument is a **rack**: a fixed list of
  modules. The cables between them are free, the list is not: every knob is a
  parameter of the plugin, and parameters that come and go would break
  automation, device views and presets.
- A different model of a filter or oscillator is **another module in the
  rack**, not a switch inside one. Modules that do not reach the output are
  not computed, so a big rack costs no more than what is plugged.
- Cables may go **backwards**. The loop hears the sample before; what comes
  back is limited so that no patch runs away.
- Cables have their own op **`setCable`**. `connect` stays for the matrix of
  the song.
- The mod matrix is the one of the 4OSC: same op `setModulation`, same
  sources, same meaning of depth. Cables carry sound, routes move knobs.
- **Unison counts as voices**: seven voices per note cost seven times as much.
- The first instrument is "Trellis", with all modules there are now.

## Consequences

- A new module is one header, one entry of its knobs and a slot; a new synth
  type is a rack with a name.
- An instrument that gets a new module gets new parameters at the place of
  the slot; old songs keep their values, as those are stored by name.
- A loop costs about half as much CPU again.
- Test: `trellis_flow`.
