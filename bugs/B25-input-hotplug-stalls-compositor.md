# B25: Plugging in an input device stalls the compositor

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.6.0–0.7.46
- **Fixed in:** 0.7.47
- **Reported:** 2026-12-09, by Claude Code (Opus 5.5)
- **Found by:** R3

## What happens

When a keyboard or mouse is plugged in after start, the whole desktop
can stop drawing and stop taking input for up to 2 seconds. If udev takes
longer than that, the new device is dropped and stays dead until the next
VT switch. Nothing is logged.

## What should happen

The device is added at once without blocking the event loop.

## Steps to reproduce

Plug in a USB keyboard or mouse while a window is animating, then watch
for a pause. The stall lasts as long as udevd takes to run its rules for
the device.

## Cause

`src/backend/input_uevent.c` subscribed to the kernel's uevent group (1).
The kernel's "add" arrives before udevd has processed the device. The
handler called `libinput_path_add_device()` at once. libinput's path
backend (`src/path-seat.c`, `udev_device_from_devnode`) then polls with
`msleep(10)` up to 200 times until udev marks the device initialized. It
needs the `ID_INPUT*` tags from udev, and `evdev.c` rejects an untagged
device with "not tagged as supported input device". wlroots avoids this
because its libudev monitor listens to udevd's group, which fires only
after initialization.

The 2 KiB receive buffer was also too small for udev messages, which can
be up to 8 KiB.

## Fix and verification

0.7.47 binds the hotplug socket to udevd's group (2). It accepts only
messages from a root userspace sender (`SCM_CREDENTIALS` uid 0,
`nl_pid != 0`). It parses the libudev monitor header and properties with
bounds checks (`tp_input_uevent_parse`), and it drops truncated messages
from an 8 KiB buffer. There is still no libudev dependency. Regression
test: `test_udev_monitor_parse` in `tests/test_input_backend.c`.
Hardware check on bosgame: still to do (plug in a USB device during an
animation).
