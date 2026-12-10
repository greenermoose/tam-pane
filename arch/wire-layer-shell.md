# Native Wayland layer-shell

0.8.6 implements layer-shell v4 on the private native display. The
pinned XML supplies the ABI. The local wlroots reference at
`42c5c04d` informed configure acknowledgment, anchoring, reservations,
and popup-parent lifetimes. The live desktop switches to the native
display in 0.8.14.

## Surface state and output arrangement

The layer role is permanent for the lifetime of its surface. Its role
object owns the pending settings, committed snapshot, and outstanding
configure serials. A bufferless commit starts the handshake. A client
must receive a configure before attaching a buffer and acknowledge
one before mapping. An acknowledgment consumes that serial and all
earlier serials, and the next commit publishes the acknowledged serial.
Null-buffer unmap restores the initial role settings and starts a new
handshake. An explicit output binds the surface to that output. Null
uses the selected output at role creation. Without an available output,
the server sends `closed`.

The native host supplies selected-output and enabled-output policy. It
consumes committed layer snapshots and usable rectangles, and uses
those to place surface trees, set output membership and scale, and
reflow windows. Reservation uses the committed zone plus the margin on
its reserving edge. Only mapped surfaces with a valid v4 exclusive
anchor reserve space. They reserve from overlay down to background,
in creation order within each layer. Other surfaces use the remaining
usable area, with zone -1 using the full output. Placement uses the
mapped buffer's logical size so a smaller surface can be centered
between opposite anchors. Margins and coordinates use wide arithmetic,
and reservations saturate at the remaining extent. A disabled output
hides its layers and clears the usable rectangle. Removing an output
closes its layers and clears their output association before the output
handle can be freed.

## Focus and popup ownership

The native registry uses tam-pane's existing privileged-global policy.
The keyboard resolver checks exclusive overlay authorization independently.
It searches overlay before top and prefers the selected output within
each priority. Exclusive requests on bottom and background follow
normal focus policy. On-demand layers can receive focus when selected
by the host. The host retains ordinary focus and passes the resolver's
answer to the seat, refreshing it when layer eligibility changes.
Session lock suppresses layer keyboard focus.

An xdg popup with a null xdg parent can acquire a layer parent before
its initial commit. Its snapshot carries that layer directly. Nested
popups keep their xdg parent links, with their constraints derived from
the layer's full output translated into each parent's coordinates.
The existing xdg grab path verifies seat and input serials against the
popup's parent surface. Popups inherit layer keyboard eligibility.
Unmap, output loss, and role destruction dismiss descendants from the
leaves up and clear focus and grab references.

## Configure cost

Layout work runs after the request batch and is restricted to dirty
outputs. Position-only changes avoid redundant configure events, and
content-only commits skip arrangement. Configures use four inline
serials, grow only for clients with more outstanding requests, and
pause at 64 outstanding serials. When a client frees space, the next
configure uses the latest layout. A batch flushes each affected
connection once. The steady-state protocol benchmark is
`make bench-wire-layer`. Frame timing and GPU work belong to the
desktop cutover measurements.
