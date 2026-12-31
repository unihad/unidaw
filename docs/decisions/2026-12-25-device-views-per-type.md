# Own device views: one per device type, in the config folder

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-25
- **Follows:** [2026-12-06-ui-layout-and-view-model](2026-12-06-ui-layout-and-view-model.md)
  (a layout is the workplace, not the song)

## Context

The card of a plugin shows its parameters as a list of sliders. For 0.5 the
user builds an own panel per instrument or effect from knobs, sliders,
switches and other controls, and an agent can do the same. Open were: does a
view belong to the device type or to one instance in a song, and where does
it live.

## Decision

1. **One own view per device type** (plugin format + uid). It opens with
   every instance of that device, in every song. The built-in Sampler and
   the Drum Kit are the same device, so they share one.
2. **It lives in the config folder**: `<config>/device-views/<format>-<uid>.json`,
   format `unidaw-device-view`, version 1 — next to the views of the UI.
   No song version, no node action, no undo step; deleting has Undo in the
   status line.
3. **Controls on a grid** (1–12 columns): knob, slider, switch, choice,
   envelope, value, label. An element binds a parameter (stored with its id,
   because some plugins rename parameters with the preset) or a setting.
4. **A control sends `setParameter`**, the same op as the parameter list. So
   undo, automation recording, linked modules and guided steps work without
   an extra path.
5. (Replaced by
   [2026-12-26-built-in-device-views](2026-12-26-built-in-device-views.md).)
   **Without an own view nothing changes**: the parameter list stays, and
   with a view it is one click away ("All parameters").
6. UI and agent use the same ops: `listDeviceViews`, `getDeviceView`,
   `setDeviceView` (the whole view), `deleteDeviceView`.

Rejected:

- A view per instance or per project: the same panel would have to be built
  again for every song and every track.
- Free pixel positions: a grid stays readable in the docked card, the
  floating card and on the phone.

## Consequences

- A song opened on another computer shows the parameter list there until
  the view file is copied.
- Views that ship with unidaw can come later as a layer below the own view:
  the own view wins.
