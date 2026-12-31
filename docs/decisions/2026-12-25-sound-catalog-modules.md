# Sound catalog: modules as a frame, a swap is its own rare step

- **Status:** accepted (2026-12-25)
- **Date:** 2026-12-25

## Context

`tools/explore_sounds.py` finds new sounds by turning random parameters of
presets. Some instruments have switches that exchange a whole module: another
oscillator or filter model. Then the model decides which controls act at all.
Measured on one with 5 oscillator, 4 high-pass and 5 filter models: of 59
oscillator controls 15 to 32 act per model, only 7 under all of them. Steps
that turn the others are wasted. Another oscillator model gave a new sound in
9 of 20 tries, another filter model in 4 of 20, an ordinary step in 3 of 40.

## Decision

1. **Module map.** `tools/profile_modules.py` measures per model which controls
   act, in several presets, and writes it to the profile (`modules`). Only the
   names of the switches are given (`coreset.json`).
2. **Ordinary step:** draws only controls that act under the models of the
   sound.
3. **Module swap:** about every tenth candidate. The controls of the new module
   take the values of a preset that uses this model.
4. **Learning per model:** how often a control changes the sound is counted per
   model.
5. **Starting points** go in turn across the combinations of models.
6. **Search:** presets and explored sounds name their models (`modules`),
   `findPresets` finds them.
7. **Steps:** a switch or stepped knob only gets one of its steps, read from
   the plugin at the start. With a value between two steps the same sound can
   differ between the plugin sandbox and the unidaw process (seen in a sample
   of 60: 5 sounds).

Rejected: exploring every combination on its own (many times the run time, many
near duplicates) and never changing a module (misses the step that finds new
sounds most often).

## Consequences

- Instruments without `modules` in `coreset.json` are explored as before.
- The map also names, per module, the controls to measure when an instrument
  is rebuilt.
- A control that acts only together with a setting none of the measured
  presets has can be missing in the map; it is then never turned in that module.
