# B47: Hovering the bar disconnects the dock

- **Status:** Fix available
- **Severity:** high
- **Affected versions:** 0.8.25 observed, native public socket since 0.8.23
- **Fixed in:** 0.8.26
- **Reported:** 2026-12-11, by Fred Horch

## What happens

Hovering a bar widget that opens a panel makes the bar disappear. The
dock logged Wayland error 4 on its popup's xdg_surface, `popup is not
mapped`, and exited. systemd restarted it two seconds later. Journal
2026-12-11 23:47:39 EST.

## What should happen

The hover panel opens at its fitted size and the dock stays connected.

## Steps to reproduce

On the native public socket, create a layer popup and call
`xdg_popup.reposition` before its initial commit, or after the initial
configure but before a buffer maps it. tam-atom does this when it fits
a hover panel to its content (`layer_popup_fit` in `src/ui/win.c`
repositions before the popup is configured).

## Cause

tam-pane treated `xdg_popup.reposition` on an unmapped popup as a fatal
protocol error. xdg-shell defines no error for that case, and mapping
is compositor-side state the client cannot observe race-free. wlroots
does not check it. In 0.8.24 tam-pane dismissed every grabbing dock
popup at once (B43), and requests on a dismissed popup are ignored, so
the check stayed hidden until the B43 fix let the popup live.

## Fix and verification

Accept the reposition in any live state. Before the initial commit the
rules and token are stored; the initial configure places the popup from
them and sends `repositioned` with the token. After the initial
configure the reposition schedules a configure as usual. wlroots 42c5c04d
asserts on this path before the initial commit; tam-pane handles it.

`test_wire_layer` repeats the dock's order: grab, assign the layer
parent, reposition, commit, then reposition again before mapping. It
fails on 0.8.25 with `popup is not mapped` and passes on 0.8.26.
Physical verification is pending.
