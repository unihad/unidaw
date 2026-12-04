# Units: `real` is the displayed number in the reported unit

- **Status:** accepted — implemented in 5e21a41 (branch `q3-einheiten`)
- **Date:** 2026-10-24

## Context

The field tests tripped over units several times (1g P7, 1h P12, 1j P8,
1l P8, 1m P11). Facts (agent `kleinkram`, 2026-10-24): in 4OSC the amp
envelope is in ms, filter and mod envelope in seconds, although
`listParameters` reports "ms"; percent controls compute 0..100; recipes
store the internal engine value without a unit; `setAutomation` only
knows 0..1 for plugin parameters.

## Decision

`real` means everywhere the displayed number in the reported unit: times
in ms, levels in dB, shares in % (0..100). Error messages name the
unit. Recipe summaries show `real` and `unit` like `listParameters`.
`setAutomation` also takes `real` per point; `value` 0..1 stays.

## Consequences

- 4OSC filter/mod envelope: `real` changes from seconds to ms — a break
  for callers that send seconds today.
- Stored recipes: the sound lives in the plugin state, only the display
  numbers change.

## Addendum 2026-10-25 (decisions E1, E5)

- 4OSC pan: real −100..100 % (L negative), text "-50%" instead of
  "50L"/"50R" (before, listParameters reported real 50 for both sides).
- 4OSC level (master) in dB, fine tune in ct.
- Implemented as engine patch `dawd/patches/tracktion-fourosc-units.patch`;
  percent texts (pan, detune, pulse width) convert real directly instead
  of via the text search (which hit the edge: −50 → "-51%").
