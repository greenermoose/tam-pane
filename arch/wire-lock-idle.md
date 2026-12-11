# Native session lock, idle, and shortcut inhibition

0.8.9 adds four globals to the private libtam-wire server. The pinned
Wayland XML defines the protocol. The wlroots checkout at `42c5c04d`
informed configure acknowledgment, inert objects, and idle event ordering.
The native host connects these protocols to the live compositor in 0.8.17.

## Lock and presentation

The registry grants the session-lock global to a same-UID connection
adopted with the locker role. A request acquires the display's lock state
immediately. The seat clears focus and held input, the shell dismisses
popups and invalidates activation, and data devices cancel drags and
withhold focused selections. A second locker receives `finished`.

The host starts with an opaque cover on each live output and suppresses
normal content. It schedules those frames through `lock_frame_needed`.
Before submitting a secure frame it captures that output's
`tp_wire_lock_frame_token` and confirms it through
`tp_wire_lock_frame_presented` after successful presentation. A new
attempt or output configuration invalidates the previous token. New
outputs start covered. Remove an output from the barrier only after its
scanout is quiescent. Retire any outstanding callbacks that hold the
output pointer before removing it.

Only after every live output confirms coverage does the wire server send
`locked` and publish client lock content. A disconnect or abandoned
request leaves the display locked with opaque covers. A replacement
locker gets a fresh presentation barrier. Only an acknowledged owner's
`unlock_and_destroy` restores the desktop. Input while covered can target
only the acknowledged lock surface tree.

## Lock surfaces and lifetime

A dedicated role ties one surface to each output. Configures carry
logical dimensions and use a bounded serial queue. Acknowledging a
configure consumes it and its predecessors. If the queue fills, the next
acknowledgment makes room for the current geometry. Post-ack commits
require a non-null buffer and exact post-transform, post-viewport surface
dimensions. An output resize covers the output while its existing buffer
has the old size. Destroy, removal, and unlock detach host and seat
references. Detached child protocol objects accept their destructor.

Host callbacks run on the display thread. They may schedule new frames
or update focus and visibility. They defer dispatch and object lifetime
changes until return. Render the display-level cover on entry and use
`lock_surface_changed` to replace or withdraw the client layer on an
individual output.

## Idle and shortcuts

The host reports physical activity before applying bindings and grabs,
and publishes effective visibility after its scene or tag policy changes.
Visible surfaces with buffers inhibit ordinary idle. While locked, only
eligible lock content can inhibit it. The ordinary timeout restarts when
the final inhibitor stops applying. Existing idled notices resume on
activity. The v2 input-only path ignores inhibition.

One monotonic timer handles positive deadlines for the display. It
validates its deadline against the most recent input at wakeup. A burst of
input updates one timestamp and avoids per-subscription timer updates.
Only subscriptions that actually idled need a resumed event. Zero
timeouts transition immediately when eligible.

A shortcut inhibitor is indexed by its surface, since the native server
has one seat. Focus moves directly between inhibitors and sends events on
effective changes. Lock disables shortcut inhibition and clears focus.
The host owns the decision about which local bindings it permits outside
ordinary shortcut dispatch. Benchmark scope and results are in
[PR10](../perf/PR10-wire-lock-idle.md).
