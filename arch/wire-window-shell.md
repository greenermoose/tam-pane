# Native Wayland window shell

0.8.5 adds xdg-shell v7, xdg-decoration v2, and xdg-activation v1
to the private native display. It uses the native surface, seat, and
output resources from 0.8.3 and 0.8.4. The desktop switches to these
handlers in 0.8.14. [Native layer-shell](wire-layer-shell.md) supplies layer popup parents.

## Roles and transactions

An xdg_surface reserves its wl_surface. Assigning a toplevel or popup
makes that role permanent for the lifetime of the wl_surface. The
role object can be destroyed and recreated with the same role.
The surface precommit hook checks the initial bufferless handshake,
configure acknowledgment, popup parent, and size limits. The
postcommit hook publishes the selected configure, geometry, size
limits, and map state. Null-buffer toplevel unmap clears old metadata
and requires a fresh handshake. Popup dismissal removes descendants
before their parent. Disconnect teardown clears queued work, grabs,
and role links before releasing resources.

The host receives the initial commit, committed state, role teardown,
and typed window requests. It supplies toplevel configure policy and
popup constraint boxes. It also supplies effective focus and forwards
outside clicks to popup dismissal. The grab callback identifies the
top popup for host keyboard focus and the client for pointer routing.
The committed role snapshot carries the popup's parent-relative
placement and the effective window geometry, including subsurfaces.

## Configure cost

One deferred job drains dirty windows for the display. It compares
wire-visible state, emits role and decoration events before the
terminating xdg_surface.configure, and flushes each affected client
once. A four-entry inline queue grows only when client acknowledgments
fall behind. At 64 outstanding serials, the window keeps its latest
requested state until an acknowledgment makes room. Consuming a
serial retires it and its predecessors. The latest acknowledgment
takes effect at the next surface commit.

Positioners are copied at get_popup and reposition. Geometry uses
wide arithmetic with checked conversion, and applies flip, slide,
then resize inside host-provided bounds. Reactive popups reuse their
snapshot when the parent or bounds change. Decoration rides the
configure queue. Resource generations keep a response for an old
decoration object from affecting its replacement. Tiled windows use
server-side decoration. Floating windows accept explicit client-side
decoration.

## Input and activation

A bounded seat history records serials from delivered pointer buttons
and keyboard keys when the shell is enabled. Focus loss clears the
relevant history. Interactive move and resize require a matching
pointer press. Popup grabs require a recent press on their parent
surface tree and follow the topmost popup. Activation grants require
an input serial at most five seconds old and verify the initiating
surface when supplied. A random token expires after 30 seconds and
is consumed once, including when the target cannot receive activation.
The app ID is a hint. Locking dismisses grabs and invalidates tokens
and serials. The host decides how an accepted activation reveals a
mapped toplevel.

The pinned Wayland XML defines the contract. The wlroots checkout
at `42c5c04d` provided reference behavior for lifetimes, positioners,
and decoration and activation sequencing. See the
[shell configure benchmark](../perf/PR06-wire-shell.md) for measured
protocol cost. Desktop frame timing follows the cutover.
