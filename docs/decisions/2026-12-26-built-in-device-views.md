# Built-in device views: every device opens with a panel

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-26
- **Follows:** [2026-12-25-device-views-per-type](2026-12-25-device-views-per-type.md);
  replaces its point 5 (without an own view the parameter list stays)

## Context

The user can build a panel per device type. Without one the card was a long
list of sliders. For 0.5 every device should open with a sensible panel that
is also a start for an own one.

## Decision

1. **The built-in view is the default.** A card opens with the own view if
   there is one, else with the built-in one. "All parameters" is one click
   away.
2. **Built-in instruments and effects have a file** in `dawd/device-views/`,
   same name and format as an own view, the important parameters first. On
   big devices the view is a selection, not everything.
3. **Any other plugin gets a view made from its parameters**: at most 24
   controls, chosen by their names and the measured profile, grouped by the
   words their names share. It is made when it is needed and not stored.
4. **Edit on a built-in view starts an own one from it**; the built-in one
   stays and can be shown next to the own one. "Build a view" starts empty.
5. The Sampler (and Drum Kit) has no parameters, so it has no view; its card
   shows the samples.
6. The preset list, the modulation matrix of the 4OSC and the samples stand
   below the view as they did below the list.

Rejected:

- Copying the built-in view into the config folder at the first opening:
  later versions of unidaw could not improve it.
- Files for third-party plugins: their parameters change with the version,
  and a generated view covers all of them.

## Consequences

- A new built-in device ships its file in `dawd/device-views/`;
  `builtin_views_flow` fails without it.
- `getDeviceView` returns a view also without an own one: `source` (own,
  shipped, generated) and `own` say which.
