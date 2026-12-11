# Native output control

0.8.10 implements output management v4, output power v1, and gamma
control v1 on libtam-wire. The host opts in on its private native
display. 0.8.20 connects those globals to live monitor, power, and
gamma state on that private display; the public socket still uses
wlroots through 0.8.22. All three globals follow the existing same-UID
policy for connections outside a Wayland security context.

The pinned protocol XML defines the wire behavior. wlroots at
`42c5c04d` was the reference for serial validation, versioned events,
and ownership of exclusive controls. The server and client use
tam-pane's own data structures and handlers.

## Heads, modes, and transactions

The host creates core outputs and publishes batches of management
snapshots. Each live core output points directly to its management
head. Name, description, physical dimensions, make, model, and serial
number are captured when the head first appears. Publish those
properties before announcing the head. The backend supplies nonzero
mode keys unique within each head. A current custom mode uses key
zero and has a synthetic protocol mode object while in use.

Bindings index mode objects by mode slot. Property-only changes retain
the mode objects. An inventory change retains matching keys and
properties, finishes obsolete mode objects, and announces replacements.
Scale uses Wayland 24.8 fixed point throughout. Enablement describes
layout membership. An unpowered head can still be enabled in layout.

Each changed batch sends the relevant property events followed by one
`done`. An identical batch needs no allocations or events. The host can
publish changes before any client binds. During hot removal the control
objects are detached before the core output disappears, and the
management serial advances before the next request can run.

Each configuration snapshots one serial and holds one indexed entry
per head. Per-head flags record which heads and properties have been set.
Staleness takes precedence at submission, even when hot removal has
made a referenced object inert. An apply or test consumes the
configuration. Its children are retired and exactly one result is
queued unless the request causes a protocol error.

The host callback receives the complete candidate synchronously. Test
can validate backend feasibility. Apply must commit the candidate or
restore the prior state before reporting failure. The server has
already prepared its candidate storage and publishes the resulting
management changes only after success. The host owns hardware
transactions, effective core output geometry, and any output policy
such as whether to allow a configuration with no usable heads.
Callbacks run on the display thread. They defer protocol dispatch,
inventory publication, and output or display teardown.

## Power and gamma

Power and gamma each have one exclusive per-output slot. The power
slot reports its initial value and later committed changes. An
unsupported mode or a lost output invalidates the control. Physical
power can change without invalidating an output-management serial.

Gamma accepts a readable regular file with exactly three native-endian
`uint16_t` ramps. A lazy reader processes up to 16 queued or completed
uploads in order and signals an eventfd. Its jobs contain descriptors,
lengths, and a control token. The display thread checks that token
before invoking the host, so stale jobs cannot act on a replacement
control or a removed output. Teardown detaches the reader from the
display and lets it free its own storage after any pending file read.
The worker lives only as long as its display or an in-flight read.
The host copies or converts an accepted table once and restores its
baseline when the control ends. The protocol code has no per-frame
work.

## Client

`tam-pane-output` uses the shared protocol tables and a bounded
poll loop. Discovery takes the first complete manager snapshot. The
client matches advertised timings before falling back to a custom mode,
submits a single complete request, and waits for the result. It uses
the same Wayland connection environment as the nested backend. The
retirement check verifies that the shipped client has no dynamic
libwayland-client dependency.

[PR11](../perf/PR11-wire-output-control.md) records publication CPU,
event-loop overhead, and client delivery times against wlroots.
