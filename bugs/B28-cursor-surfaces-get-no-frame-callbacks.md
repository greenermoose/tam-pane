# B28: Client cursor surfaces get no frame callbacks or enter/leave

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.7.16–0.7.46
- **Fixed in:** 0.7.47
- **Reported:** 2026-12-09, by Claude Code (Opus 5.5)
- **Found by:** R3

## What happens

A cursor that a client draws itself (`wl_pointer.set_cursor` with a
surface) never gets `wl_surface.frame` done events, `wl_surface.enter`,
or `wl_surface.leave`. Animated client cursors freeze on their first
image. A client that asks for a frame callback on each cursor commit
piles up callbacks in the compositor until the surface is destroyed.
Clients cannot tell which output's scale the cursor is on.

## What should happen

As in wlroots' `wlr_cursor.c`, the cursor surface enters the outputs it
is shown on, leaves the ones it is not, and gets frame done on each frame
of an output that shows it.

## Steps to reproduce

Hover over a client that animates its own cursor surface (for example a
busy cursor drawn by the client rather than a named shape), and watch it
stay on one image.

## Cause

`src/backend/cursor.c` shows the surface buffer through
`wlr_output_cursor_set_buffer` and never calls
`wlr_surface_send_frame_done`, `wlr_surface_send_enter`, or
`wlr_surface_send_leave`.

## Fix and verification

0.7.47 tracks, for each output cursor slot, whether the client surface
has entered that output. It sends `wl_surface.enter` when the image goes
up on an output, and `wl_surface.leave` when it comes down, when the
image is replaced, or when the cursor is destroyed. The monitor frame
handler calls the new `tp_cursor_send_frame_done()` next to the
scene-node frame done, so callbacks are paced by the output that shows
the cursor. No headless harness drives a client cursor surface yet, so
this was checked by reading the code; `test_cursor` and the pointer
suites still pass. Hardware check on bosgame: still to do.
