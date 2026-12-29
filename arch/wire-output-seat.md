# Native Wayland output and seat

0.8.4 adds wl_output v4, xdg-output v3, wl_seat v9, and cursor-shape
v2 to the native display. A host supplies output snapshots and receives
cursor changes. It supplies effective pointer and keyboard focus after
hit testing, grabs, and shortcut policy. `wire/seat.c` owns resources and keyboard focus.
`wire/seat_pointer.c` delivers pointer events and tracks grabs. Both use
the private seat header for serial generation and event forwarding.

## Output identity and completion

One output handle owns a snapshot of the current pixel mode, physical
geometry, integer buffer scale, and independent logical geometry.
The layout supplies logical dimensions after fractional scaling and
transform. Core geometry uses origin zero, as in wlroots. Xdg-output
reports desktop position. Updates compare whole snapshots and queue
only changed properties. Core and xdg properties go out before one
wl_output.done per affected core binding. Xdg-output v1 and v2 use
their own done event. V3 uses its own deprecated event as a fallback
when the core binding cannot receive done.

Surface membership is recorded once per surface and output and linked
from both ends. Enter and leave reach each live binding owned by the
surface's client. A late binding receives state before its existing
surface enters. A presentation sample resolves its output handle
against the same live bindings when it completes. The host completes
or discards affected samples before removing an output.

Removal queues leaves and detaches bound resources before withdrawing
the global. The registry can retain a small retired output record
while bind requests race with withdrawal. A racing bind gets an inert
resource it can release. Existing resources remain destructible. The
server resolves associations by resource identity so a recycled object
ID cannot be mistaken for a released binding.

## Input and cursor lifetime

One display owns the seat. Pointer and keyboard resources live in
separate client-local lists. Focus reaches those lists directly through
the surface owner. Steady events walk only the relevant resources and
allocate no seat-side event records. Motion compares the exact 24.8
coordinates clients receive. Pointer frames track whether each resource
has pending events. Wheel events carry value120 from v8 and relative
direction from v9. Earlier clients receive accumulated detents, with
axis source emitted once per resource in frames that carry scroll data.

The keyboard caches one sealed, read-only XKB_V1 memfd per installed
libtam keymap. Sends duplicate the fd through libtam-wire. Older
clients can map it read-only with MAP_SHARED and newer clients use
MAP_PRIVATE. Installation finishes before the old fd is replaced.
Focus snapshots contain logically held evdev keys and modifier masks.
A capability loss clears focus and retires the affected device objects.
Clients create fresh objects after capability returns. Touch and tablet
tools have no native producers in this milestone.

Cursor requests use the current pointer enter serial and the focused
client identity. Releasing one pointer proxy leaves its cursor-shape
devices tied to the underlying seat capability. Capability loss makes
those devices permanently inert. Cursor and subsurface assignments
last for the life of the wl_surface. A cursor uses an empty input
region. Committed offsets subtract from its hotspot. Focus or cursor
surface destruction clears the seat's reference before host teardown.

The pinned XML specifies the wire contract. The wlroots checkout at
`42c5c04d` provided reference behavior for output completion,
capability changes, focus, and scroll compatibility. The benchmark
measures protocol emission and transport with equivalent client-visible
events. Desktop frame timing remains a separate cutover measurement.
