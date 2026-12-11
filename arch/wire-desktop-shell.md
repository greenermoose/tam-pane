# Native desktop shell

0.8.8 adds wlr foreign-toplevel management v3, ext foreign-toplevel
list v1, and ext-workspace v1 to the private native display. The pinned
XML defines the wire contract. The wlroots reference at `42c5c04d`
informed output binding, parent ordering, stop behavior, and workspace
transactions. The private native host connects those protocols to
compositor window and tag state in 0.8.19. The public socket still uses
wlroots until 0.8.23.

## Windows and subscribers

One record tracks a native xdg-toplevel while it is mapped. The shell
owns its strings and parent relationship. The host publishes focus,
fullscreen, and output through `tp_wire_desktop_window_state`. It can
publish these during the first mapped callback, before the initial
snapshot goes out. Each map gets a fresh identifier combining a random
display generation with a monotonic counter. All ext-list handles for
that map receive the same identifier.

Each manager bind receives independent handles. For wlr v3, the server
announces all handles before sending initial parent references. For
ext-list, it sends each handle's full snapshot immediately after its
announcement. Later updates visit only that window's handles and send
`done` after the changed fields. Output events use the recipient's
own core bindings, including duplicate and late binds. Unmap closes
the handles and detaches their window references. Both list managers
can stop announcements while existing window handles stay live.

The display validates the seat and optional output before calling the
host for activate, fullscreen, or close. The host retains authority
over what those requests do. The current desktop policy ignores
maximize, minimize, and rectangle hints. Negative rectangle dimensions
are a protocol error on a live handle. Window controls are suppressed
during session lock.

## Workspaces

The first call to `tp_wire_desktop_tags` publishes one group for the
output. Its nine workspaces have names 1 through 9, zero-based
coordinates, and IDs derived from the output name and tag. The mask
represents the host's actual view. The group advertises fixed membership
and the workspaces advertise activation and deactivation when the host
provides a commit callback.

Each manager binding stages up to 256 actions in a reusable array.
Commit delivers them in wire order as one host callback. The host can
publish changed masks during that callback, and the server ends the
transaction with one `done` per affected manager. Disconnect, stop,
and lock discard staged work. Output removal drops entries for that
output, sends membership leaves and removal events while the corresponding
objects are still valid, and makes the retired resources inert.
The native host runs callbacks on the display thread and defers
destructive operations until they return.

## Access and cost

The three globals use the existing same-UID, direct-connection rule
and are hidden from security-context clients. Window updates share
the existing socket write queue. Unchanged window state and tag masks
skip event generation, and state arrays fit on the stack. The
`bench-wire-desktop` target measures desktop-protocol CPU and latency
with identical clients on both servers.
