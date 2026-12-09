# B26: Unplugging a device after a VT switch leaves a ghost device

- **Status:** Fix available
- **Severity:** low
- **Affected versions:** 0.6.0–0.7.46
- **Fixed in:** 0.7.47
- **Reported:** 2026-12-09, by Claude Code (Opus 5.5)
- **Found by:** R3

## What happens

After any VT switch, unplugging an input device does not remove it.
Its `wlr_keyboard` or `wlr_pointer` stays in the seat, and its session file
descriptor stays open. Each replug adds a new device beside the ghost.

## What should happen

Unplugging removes the device, its seat entry, and its fd.

## Steps to reproduce

Switch to another VT and back. Unplug a USB keyboard. The keyboard count
in the seat (for example from `tam-pane` debug logs of new and destroyed
inputs) does not go down.

## Cause

`input_backend.c` kept the `libinput_device` returned by
`libinput_path_add_device()` in `tracked[].li_dev`. On `libinput_resume()`,
libinput's path backend (`path_input_enable` in `src/path-seat.c`) creates
new device objects from its stored udev devices. `libinput_path_remove_device()`
on the old object removes the path entry, but `path_disable_device()` only
removes a device that is still in the seat list. The live new object is
not there under the old pointer, so it survives.

## Fix and verification

0.7.47 re-points the tracked entry to every newly added device object
(`tp_input_track_device`, matched by `/dev/input/<sysname>`), so removal
always targets the live object. The fake-ops unit harness has no real
libinput objects, so this fix was checked by reading the code. Hardware
check on bosgame: still to do (switch VT, then unplug and replug).
