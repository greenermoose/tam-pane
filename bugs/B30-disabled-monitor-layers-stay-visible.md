# B30: Layer surfaces on a disabled monitor stay visible and can keep focus

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.2.17–0.7.46
- **Fixed in:** 0.7.47
- **Reported:** 2026-12-09, by Claude Code (Opus 5.5)
- **Found by:** R3

## What happens

When a monitor is disabled through output management, its layer surfaces
(bar, wallpaper, panels) stay in the scene, placed against an empty area
at the layout origin, so they show on top of the monitor at (0,0). An
exclusive keyboard layer on that monitor still takes the keyboard. Lock
surfaces of a disabled monitor move to (0,0) the same way.

## What should happen

A disabled monitor's layer and lock surfaces are hidden and take no
focus until the monitor is enabled again.

## Cause

`deactivate_disabled_monitor()` in `src/monitor.c` zeroes the area and
does not hide the layers. `tp_layers_arrange()` then places every layer
surface in a 0x0 box, `exclusive_layer()` in `src/focus.c` still scans
the monitor, and `tp_session_lock_arrange()` moves lock surfaces to the
zeroed area.

## Fix and verification

0.7.47: `tp_layers_arrange()` disables the layer trees of a disabled
monitor and enables them again when it is enabled; the monitor's usable
area is zero. `exclusive_on_monitor()` skips a disabled monitor, and
disabling a monitor that holds the focused layer refreshes focus. Lock
surfaces of a disabled monitor are hidden. The full suite passes.
