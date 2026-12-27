# B59: The composer closes when the mouse moves

- **Status:** Fix available
- **Severity:** high
- **Affected versions:** 0.9.2 to 0.9.10
- **Fixed in:** 0.9.11; Fred has not tried it yet
- **Reported:** 2026-12-27, Fred: "Now when I do Caps Lock and move the mouse
  at all, it just closes." It also closed after Caps Lock, then PrtSc.

## What happens

With `focus_follows_mouse` on, moving the mouse by one pixel closes the
composer if the pointer is under its panel. Moving into another window closes
it anywhere. PrtSc alone does not close it, but the next movement does.

## What should happen

The composer stays open until you finish or cancel it.

## Steps to reproduce

1. Put the pointer in the middle of the display, over a window.
2. Press Caps Lock, then move the mouse.

## Cause

The composer's own panel counts as "no window" under the pointer, so a
movement there cleared the window focus. Since 0.9.2 (KB13) any focus change
cancels the composer.

## Fix and verification

Moving the pointer changes neither the focused window nor the selected display
while the composer is open (`after_motion` in `src/input/pointer.c`). Clicking
another window, locking, a layout change and a reload still close it.

`test_composer` (`make test-input`, suite `--composer`) moves the pointer under
the panel, into another window and onto another display, each with and without
PrtSc. It fails on 0.9.10 and passes on 0.9.11.
