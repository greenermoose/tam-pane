# B43: Opening a dock popup disconnects the bar

- **Status:** Fix available
- **Severity:** high
- **Affected versions:** 0.8.24 observed, native public socket since 0.8.23
- **Fixed in:** 0.8.25
- **Reported:** 2026-12-11, by Fred Horch

## What happens

The pointer moves, but clicking a top-bar item that opens a popup can make
the bar disappear. Other clients and the compositor stay running.

On the reported session, the dock logged Wayland error 0,
`popup requires a live, uncommitted role with no parent`, and exited.
Journal boot `d881cd60-9245-4ff5-910c-e8ff8ea84dee`, 2026-12-11
22:51:10–22:51:34 EST.

## What should happen

Clicking or hovering a dock item that has a popup opens it. A denied
grab leaves the dock connection open.

## Steps to reproduce

On the native public socket, create an XDG popup with a null parent,
request its grab, assign its layer parent with `get_popup`, then commit.
This is the order used by the dock. The protocol test reproduces the
same fatal error against the 0.8.24 implementation.

## Cause

tam-pane evaluated the grab immediately. With neither parent set yet,
every input origin failed the parent check and tam-pane dismissed the
popup. The subsequent `get_popup` then rejected the dismissed role as
a fatal protocol error. The native grab policy also lacked the dock's
hover serial path and required the button to remain down while the
client's request was in flight. A successful grab could also clear
keyboard focus while its surface was still unmapped or when the parent
bar had keyboard interactivity disabled. Clicking another client's
window left the grab installed.

## Fix and verification

Evaluate a parentless grab when the layer parent is assigned. Accept a
recent press after release, or the current pointer-enter serial for the
matching layer. Press-opened and hover-opened popups take keyboard
focus once mapped. An outside click
can dismiss a grab, and a late parent assignment after dismissal is
ignored. `test_wire_layer` covers the dock's request order, hover, fast
release, and keyboard focus. Physical dock verification is pending.
