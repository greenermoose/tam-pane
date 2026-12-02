# B12: The compositor aborts when a display disconnects

- **Status:** Fix available
- **Severity:** critical
- **Affected versions:** 0.2.17 to 0.4.10
- **Fixed in:** 0.4.11
- **Reported:** 2026-12-01, by Fred ("what happened to my desktop? I see
  the kernel VT on tty1")
- **Found by:** Fred, after a resume on bosgame

## What happens

A display disconnects, for example when the machine resumes from
suspend. tam-pane moves that display's windows to another one and then
aborts:

    wlr_output_finish: Assertion
    `wl_list_empty(&output->events.bind.listener_list)' failed.

The whole session ends: every Wayland client closes and the user is
left at the console.

## What should happen

The display's windows move to another display and the session carries
on.

## Steps to reproduce

Journal: bosgame, boot d881cd60, 2026-12-01 21:54:18 to 21:54:19.
Resume from suspend-then-hibernate removed HDMI-A-1 and then DP-1;
tam-pane 0.4.10 aborted while DP-1 was destroyed. The core dump showed
one listener left on DP-1's `bind` signal, wlroots'
`surface_handle_output_bind`, belonging to a 1918x1052 xdg toplevel
(an HDMI-A-1-sized tile). Its destroy listener was still linked too,
so it was added during DP-1's destroy signal.

Displays on bosgame: DP-2 at x 0, 1536 wide; DP-1 at 1536, 2048 wide;
HDMI-A-1 at 3584. A window that is placed on DP-2 while still drawn at
HDMI-A-1's size reaches into DP-1.

Automated: the B12 part at the end of `tests/test_input_headless.c`.
A window wider than its monitor is hidden there before a second
monitor exists. When the second monitor is removed, a `window.focus`
hook makes the focus change arrange the first monitor at once, which
shows the wide window over the removed monitor's area. The test counts
wlroots' `output_enter` for the removed output on that window's buffer
during the removal: 1 on 0.4.10, 0 on 0.4.11. In the headless test,
wlroots' own scene-output cleanup then sends the matching leave, so it
does not abort; on bosgame the listener outlived that cleanup.

## Cause

`on_destroy` in `src/monitor.c` runs as a listener on the output's
destroy signal. It moves the monitor's windows to another monitor,
then refreshes focus. `tp_focus` emits a `window.focus` event; with
any listener (the shell subscribes), `tp_events_emit_window` flushes
the pending arrange at once. `arrange_monitor` switches each window's
scene node on before placing it, and `tp_client_place` moves a window
before the client resizes it. The removed output's scene output still
existed (wlroots destroys it as an output add-on after the destroy
signal), so wlroots sent `wl_surface.enter` for the output being
destroyed. That adds listeners to the output during its own destroy
signal; `wl_signal_emit_mutable` never calls listeners added after it
started, and `wlr_output_finish` asserts that none are left.

Why the listener outlived the scene output's own cleanup on bosgame
is not proven; the window's scene buffer was probably replaced or
hidden in between. The fix does not depend on that.

## Fix and verification

`on_destroy` now destroys the monitor's scene output first, which
sends leave for everything on it, and removes the output from the
layout before moving windows. Nothing can enter the output after that.
dwl's `cleanupmon` uses the same order.

Checked with `make test` on 0.4.11 (all suites pass). The B12 check
fails on 0.4.10 (`watch.count == 0`). Not yet checked in a live build
on bosgame.
