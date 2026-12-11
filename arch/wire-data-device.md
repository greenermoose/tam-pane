# Native Wayland clipboard and drag-and-drop

0.8.7 provides the core data device v4, primary selection v1, wlr-data-control
v2, and ext-data-control v1 on the private native display. The pinned XML
defines the ABI. The wlroots reference at `42c5c04d` informed offer ordering,
legacy action defaults, and drag teardown. The private native seat connects
those protocols in 0.8.18. The public socket still uses wlroots until
0.8.23.

## Selection ownership and transfers

The display owns one clipboard slot and one primary-selection slot for its
seat. Each points to a source that belongs to a client resource. The two
data-control protocols publish both slots through a shared path. A v1
wlr-data-control device sees only the clipboard. The native registry gives
control access to direct same-UID clients. Ordinary clients receive offers
through keyboard focus. The server queues the clipboard offer before
keyboard enter and revokes offers on a focus change to a different client.

The seat keeps the last 32 delivered key and button serials in a fixed
ring. Ordinary selection changes require a serial from the sender, in
the current focus generation, and at most five seconds old. Each slot
remembers the serial of its last change. A later privileged write gets a
new serial, so an older input event cannot overwrite it. Comparisons
account for 32-bit serial wraparound.

MIME strings belong to the source and are deduplicated before publication.
Each source can advertise up to 256 types and 64 KiB of string data. The
server sends an offer object, its MIME events, and then the selection or
drag enter event that names it. Revoked offers keep their protocol IDs until
the client destroys them. They lose the source reference immediately.
For a live offer and an advertised MIME type, libtam-wire queues a
duplicate of the recipient's pipe descriptor for the source. The request
closure closes the incoming descriptor on every path. Payload bytes travel
directly from source to recipient.

## Drag lifetime and host integration

A drag begins with the held initiating pointer button's serial and the
exact origin surface. The host can veto the start during its own grab.
During the drag, the seat routes pointer hit-testing and motion to data
devices. Source-less drags stay within the origin client. Sourced drags
negotiate the intersection of source and destination actions, using a
compatible destination preference or the first action in protocol bit
order. Older destinations default to copy. The first eligible data device
in the target's device list receives a sourced drop, so only one offer
can complete the operation.

An accepted drop keeps its offer alive after pointer focus returns.
A v3 or newer destination can resolve ask to copy or move before finish.
A legacy destination completes by destroying the offer. Source loss revokes
the offer, and destination loss cancels an unfinished modern transfer.
Session lock cancels active and unfinished drags and clears the input
serials that could authorize another start. Pointer capability loss cancels
the active drag.

The optional icon uses a dedicated surface role and never takes input
focus. The native callback gives the host its surface and cumulative logical
offset from the pointer. The host owns overlay placement and damage.
Icon changes follow applied surface commits, and drag end or icon
destruction hides it.

## Cost

Selection updates visit the focused client's devices and the data-control
subscribers. Drag motion visits only the target's devices and skips
unchanged coordinates. Both paths use the display's existing write queue.
`make bench-wire-data` measures the clipboard path against wlroots with
real clients and descriptor passing.
