# Push 2 display: unidaw draws it through the Linux usbfs, without a USB library

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-05

## Context

The display of the Ableton Push 2 (960 x 160 pixels) is not driven over
MIDI but over a USB bulk interface of its own. The maker's public "Push 2
MIDI and Display Interface Manual" (rev. 1.1, chapter "Display
Interface") describes it: vendor 0x2982, product 0x1967, interface 0,
bulk endpoint 0x01, a 16-byte frame header, 160 lines of 2048 bytes
(BGR565 little endian plus filler), XOR pattern E7 F3 E7 FF; the display
turns black without a frame for 2 s. The manual uses libusb in its
example. unidaw uses only these facts, no text, figure or code of it.

## Decision

- **No USB library**: unidaw opens the device node in `/dev/bus/usb`
  itself and writes with the ioctls of the Linux usbfs (claim interface 0,
  bulk transfer). unidaw only runs on Linux; libusb would be a new
  dependency for the build, the AppImage and `THIRD_PARTY_LICENSES.md`
  for two ioctls.
- **Access through a udev rule** (`dawd/udev/60-unidaw-push2.rules`,
  `TAG+="uaccess"`: the user at the seat may write the device). The
  README shows it; the AppImage cannot install it. Without the rule the
  controller still works over MIDI, and `push2` / the audio popover say
  that the display has no permission and name the rule.
- **What the display shows**: the selected track, "Mix" or the module and
  page in Device mode, the transport (PLAY/REC/STOP), name and value of
  each of the eight encoders in the column above it (the encoder in use
  marked), and along the bottom the tracks of the buttons under the
  display with the selected one light. Values are the parameter's own
  text with its unit, as `listParameters` reports it.
- **Drawn by unidaw with JUCE Graphics** and the system fonts, sent on
  change and at least every 500 ms, from a thread of its own.
- **The same picture without a device**: `push2 {display: "png"}` returns
  it, `display: "frame"` also the encoded USB frame. The audio popover
  shows it as a preview; the test decodes the frame. A test instance never
  touches USB.

## Consequences

- One `sudo` step per machine for the display; the README describes it.
- Rendering depends on the fonts of the system — tests check the
  structure of the picture (where something is drawn), not exact pixels.
- Controller and display are found independently: one can work while the
  other has a problem (permission, port).
