# B46: Focus-follows-mouse keeps keyboard focus after pointer exit

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.8.24 observed
- **Fixed in:** 0.8.25
- **Reported:** 2026-12-11, by Fred Horch

## What happens

With `focus_follows_mouse` enabled, moving off the only window and onto
the desktop leaves that window focused.

## What should happen

Pointer motion into an eligible window gives it keyboard focus.
Pointer motion away from all eligible windows clears window focus.

## Steps to reproduce

Enable `focus_follows_mouse`, open a window, and move the pointer over
the window and then onto empty desktop space. Check the keyboard focus
after each move.

## Cause

The motion handler updated focus only when hit-testing found a visible
client. An empty hit never reached the focus routine.

## Fix and verification

Apply the empty hit to keyboard focus when focus-follows-mouse is
enabled. The native public input test checks that leaving a window
clears both compositor and Wayland keyboard focus, and entering
restores them. With click-to-focus, an empty click preserves focus
as covered by B44.
