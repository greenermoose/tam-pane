# Native Wayland server

0.8.2 implements `wl_display`, `wl_registry`, `wl_callback`, `wl_fixes`
v2, and `wp_security_context_manager_v1` on libtam-wire and tam_loop.
`make test-wire-server` starts a native display in a private runtime
directory and drives it with libwayland-client. The new core builds into
tam-pane. The normal compositor still serves its full protocol set
through libwayland-server until the native ports and cutover in P6.

## Dispatch and ownership

- The caller drives one tam_loop. libtam-wire owns the connection, fd
  queues, object-ID map, signature checks, and typed child allocation.
  The server dispatches each decoded request directly through an object
  handler. It reads once per ready client and drains that receive buffer
  before yielding. It batches output for one flush at the end of the
  dispatch and watches for writability only while output is queued.
- A sync callback queues `done` and retires its client ID in the same
  turn. It needs no server-side resource allocation beyond the wire
  map. Stateful objects own their cleanup handlers, which run on
  destruction or disconnect. The compositor-side APIs run on the
  display's owning thread. Callbacks may send and retire resources.
  Display destruction and global release callbacks run without
  reentering the display lifecycle.
- Bind and handler errors queue `wl_display.error` and end the
  connection after a nonblocking flush attempt. Transport errors, a
  decoder failure, or exhausted output space close the affected
  connection. libtam-wire marks a connection failed on decode errors
  and its normal send path then rejects output. Malformed requests
  therefore receive a disconnect at this milestone.
- The public Unix socket uses libtam-wire's lock and name selection.
  Its path is removed while the lock is held. The lock file remains
  available for the next server to lock on the same inode.

## Registry and access

- A monotonic global name identifies an interface and advertised version.
  Bind validates the name, interface, version, visibility, and client ID
  before installing the object. The registry uses the same access
  decision for enumeration, changes, and guessed-name binds.
- Global removal withdraws the name from new registries. A registry
  that received `global_remove` may complete an in-flight bind until it
  acknowledges removal, is destroyed, or disconnects. Each registry
  acknowledges separately. The last one releases the retired global
  and its bind data. A client that does not use acknowledgments can
  retain retired bind data for the life of its registry.
- Global classification is shared with the existing compositor
  server. Sandbox and foreign-UID connections see only unprivileged
  globals. Unclassified globals have privileged visibility. Lock
  and capture also require a role explicitly granted to a private
  adopted connection. The role is attached to that connection before
  its first request. Peer credentials come from `SO_PEERCRED`.

## Security contexts

The local wlroots checkout at `42c5c04d`,
`types/wlr_security_context_v1.c`, was the reference for the descriptor
and lifetime rules. The broker sends a listening Unix stream socket
and a lifetime fd. The server validates the listener and sets it
nonblocking. The protocol gives the compositor use of the transmitted
listening socket. The broker closes its copy after sending it.

The context resource owns uncommitted descriptors. A successful commit
installs both watches and gives the registered listener its own
reference, so the listener outlives the broker. The lifetime fd is
watched for hangup and error without read interest. The accept callback
also checks that fd before accepting a ready connection. A hangup closes
the listener while existing clients retain references to the immutable
metadata. This uses one copy of each metadata string across accepted
clients and installs the context before any client request can run.
Sandboxed clients cannot bind the manager, and its create handler also
rejects a nested context.

## Measuring the cutover

The dispatch and lifetime choices reduce per-request work and metadata
copies. The interop suite checks ordering, backpressure, fd ownership,
and isolation. Compositing performance still needs an end-to-end
measurement after cutover. Use the same hardware, renderer, output
modes, and clients as the wlroots-backed 0.7.59 baseline. Compare CPU
time, frame latency, and missed frames under steady and bursty damage.
