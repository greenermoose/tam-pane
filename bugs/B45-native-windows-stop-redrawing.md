# B45: Visible native Wayland windows stop redrawing

- **Status:** Fix available
- **Severity:** high
- **Affected versions:** 0.8.24 observed, native public socket since 0.8.23
- **Fixed in:** 0.8.25
- **Reported:** 2026-12-11, by Fred Horch

## What happens

An open terminal can look unresponsive while the pointer moves. A live
tam-last diagnostic window logged the press and release of `a` at
23:11:01 EST and queued the character for its PTY. The character never
appeared on screen. The tty1 compositor continued to run.

## What should happen

Visible windows receive Wayland frame callbacks so that frame-paced
clients can draw the next update.

## Steps to reproduce

Map a window on the native public socket and wait for its content to be
visible. Request `wl_surface.frame` and commit. The 0.8.24 compositor
never sends `wl_callback.done` for that frame.

## Cause

The monitor frame handler completed legacy surface callbacks, native
cursor callbacks, and callbacks for windows still waiting on the initial
size configure. It had no completion path for visible native surfaces.
tam-last waits for its pending callback before drawing PTY output.

## Fix and verification

Queue each visible native surface with a pending callback on its
highest-refresh visible output. Complete the request on that output's
frame, and schedule a frame even for a callback-only commit. The native
public regression exercises an already-visible surface with no damage
in the requesting commit. In an isolated headless comparison, real
tam-last showed the first two PTY color changes and stalled on the
third with 0.8.24. It displayed all three with 0.8.25. Physical
verification remains pending.
