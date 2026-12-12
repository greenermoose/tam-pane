# B44: Clicking empty desktop space can stop typing into the focused window

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.8.24 observed, native public socket since 0.8.23
- **Fixed in:** 0.8.25
- **Reported:** 2026-12-11, by Fred Horch

## What happens

Ordinary keys can stop reaching a terminal even while the compositor
reports it as focused. Pointer movement and compositor shortcuts can
still work.

## What should happen

With click-to-focus, clicking empty space preserves the active
window's keyboard focus. For focus-follows-mouse, pointer exit clears
focus as described in [B46](B46-focus-follows-mouse-keeps-focus-on-exit.md).

## Steps to reproduce

Open and focus a terminal on one output. Click empty desktop space on a
second output, then type. The native public input test exercises the
same focus and event sequence with two headless outputs.

## Cause

The native pointer press path cleared the requested Wayland keyboard
target when no surface was hit. It did so separately from the
compositor's focused-window state, which still pointed to the terminal.

## Fix and verification

Keep the public keyboard target when a click has no eligible target.
The native public regression checks the reported window focus, the
client's Wayland keyboard focus, and receipt of both key events.
Physical keyboard verification is pending. Refocusing the terminal's
output via the control socket did not restore typing in the reported
0.8.24 session. The confirmed empty-click sequence is one cause of lost
keyboard focus.
