# Nested backend on libtam-wire (0.7.55)

Decision (2026-12-09, P6 0.7.55): the nested test backend is a
`libtam-wire.a` client. It connects to the parent compositor with
`tam_wire_connect` (the `$WAYLAND_SOCKET` fd when set, else
`$WAYLAND_DISPLAY` under `$XDG_RUNTIME_DIR`), speaks client-role
wire protocol, and presents each `wlr_output` as an SHM-only
xdg-toplevel window. `libwayland-client.so.0` is unlinked from
`build/tam-pane` (`readelf -d` and client-symbol gates in
`make test-retirement`). The separate `tam-pane-output` binary also uses libtam-wire since
0.8.10. See [native output control](wire-output-control.md).

This replaces the 0.7.29 libwayland-client implementation, whose
shapes came from wlroots `backend/wayland/` (read at 0.21.0-dev
in `~/Code/wlroots`; tam-pane links 0.20). Kept from wlroots:
the backend/output/seat split, the released-buffer cache, and
the configure-before-first-buffer commit dance. Left out, as
before: DMABUF import, tablet v2, output layers and
presentation feedback, and syncobj timelines. The honest speed
claim is narrower than frame rate (the host compositor renders
our frames): one queue with zero heap allocation per message,
O(1) object lookup by wire id, and no proxy/queue machinery.

## Files

- `src/backend/nested_wire.c`: connection, registry binds,
  the single dispatch switch, bounded pumps, the deferred-event
  ring, and send/flush with write-interest management.
- `src/backend/nested_seat.c`: `wl_seat`/`wl_pointer`/
  `wl_keyboard` objects become `wlr_pointer`/`wlr_keyboard`
  devices (one wlr pointer per seat per output, as before).
- `src/backend/nested.c`: backend/output lifecycle, the SHM
  buffer cache, host fractional-scale ownership, and backend
  creation (two `wl_display.sync` roundtrips).
- `src/backend/nested_internal.h`: the shared structs. Wire
  objects are uint32 ids plus a `data` back-pointer to the
  owning output/seat/buffer/backend, set at allocation.

Protocol tables are generated in libtam (0.29.0) by
`tools/gen-wire-protocol` from pinned XML: core `wayland.xml`
(23 interfaces, `tam_wire_protocol.h`) plus `xdg-shell.xml`,
`viewporter.xml`, and `fractional-scale-v1.xml`
(`tam_wire_xdg_protocol.h`, `tam_wire_viewporter_protocol.h`,
`tam_wire_fractional_protocol.h`). The generator gained a
`--guard` option so several generated headers coexist; the
core output is byte-identical. `make check-wire-protocol`
drifts all four pairs.

## One queue, bounded pumps

libwayland's per-object queues let the old code spin on a
private queue for the first xdg configure without touching
seat events. tam_wire has one queue, so the design makes the
old implicit waits explicit:

- **Roundtrips** (`wl_display.sync` + `poll` with a 2 s
  deadline) replace `wl_display_roundtrip` at creation: once
  to collect globals and bind, once to collect SHM formats
  and seat capabilities.
- **Configure pump**: first enable sends title/app-id/commit,
  then pumps until `xdg_surface.configure` arrives or the
  same deadline expires. The old spin had no bound and could
  hang a commit forever; on timeout the commit fails and the
  output resets to uninitialized, as before.
- **Deferred ring** (128 entries, deep-copied): while a pump
  runs, seat-family closures are copied aside (strings and
  arrays duplicated, fds taken) and replayed in order when
  the pump ends, so pointer/keyboard events are never applied
  reentrantly inside `output_commit`. Overflow drops with an
  error log; the window is one configure roundtrip.
- **Pending host scale**: `preferred_scale` during a pump is
  stored per output and fired on the pump/dispatch tail, and
  a scale learned before a callback was registered is adopted
  the same way. The monitor callback therefore never runs
  inside a commit or during monitor creation.

Flush is explicit at commit points. `tam_wire_send` queues
and dup's fds (the SHM pool fd stays caller-owned); when
flush reports `EAGAIN` the fd source gains `WL_EVENT_WRITABLE`
until the queue drains.

## Binds, versions, lifetimes

Bind versions clamp exactly as the libwayland code did:
compositor 4 (so `damage_buffer` exists), shm 2,
xdg_wm_base 2, seat 8, viewporter/fractional-scale 1. Child
objects inherit the parent's bound version from tam_wire.
Removal marks client ids zombie until the host `delete_id`;
frame callbacks are dropped by removal alone (wl_callback has
no destroy request), surfaces/toplevels/buffers send their
opcode-0 destroy first.

Closure strings and arrays point into the wire receive buffer
and die at the next read: handlers copy what they keep (seat
name, app titles are ours already). The keyboard keymap fd is
taken and closed; we ignore the host keymap as before.
Keyboard events arriving before the wlr keyboard exists are
dropped (the fd is closed by closure release).

## Host fractional scale

wlroots and the old tam-pane code negotiated
`wp_viewporter`/`wp_fractional_scale_manager_v1` from the
monitor, over a second registry borrowed from the backend.
Now the backend binds both globals at creation, creates the
viewport and fractional-scale objects per output inside
add_output (or when a global arrives late), and exposes
`tp_nested_output_host_scale`,
`tp_nested_output_has_host_viewport`,
`tp_nested_output_set_host_scale_cb`, and
`tp_nested_output_set_viewport_destination`. The monitor
keeps only `host_scale`/`host_w`/`host_h` values; pointer
mapping gates on the backend accessor. One owner for the
remote connection state, and one registry instead of two.

## Buffers

The cache is wlroots-shaped: a released wire buffer is reused
for the same `wlr_buffer` (re-locked), otherwise a new pool
is created per import (fd dup'd by the wire layer, pool
destroyed after `create_buffer`, as before). Sizes are
checked in 64-bit before narrowing to the wire's int32 pool
size; the old cast could wrap. Formats still live in a
`wlr_drm_format_set` because `wlr_output_impl` returns that
type until native `tp_output` lands (0.7.56); membership
tests convert at the boundary. Counts are in the tens, so
the list scan stays — a hash map earns nothing here.

## Correctness evidence

- `tests/test_nested_backend.c`: env matrix, null wrappers,
  create-without-parent, and a fake-parent session (tam_wire
  server thread) covering binds, seat capabilities, the
  configure pump, ack, SHM pool import, attach/frame, and
  scale adoption plus viewport destination. 54 checks,
  ASan/UBSan clean.
- `tests/smoke-headless.sh` check #16 and the nested pointer
  suites at scales 1.0 and 1.25 run the real thing: this
  client against a libwayland-server host (the headless
  tam-pane), including host fractional scale end to end.
- `make test` (unit, retirement incl. the new unlink gates,
  headless, input) plus libtam `make test-wire-protocol`
  (386 checks) and `check-wire-protocol` for all four tables.

Still open by design: nested under a real session (Fred's
trial) before any stage move; native `tp_backend` interfaces
remain 0.7.56, and the server side of tam_wire remains
0.8.2+.

## Buffer cache & memory trims (0.7.59)

- `tp_nested_get_or_create_buffer` uses a `wlr_addon` fast path for
  O(1) lookup of released cached buffers and resolves `tp_buffer`
  once on cache miss.
- `TP_NESTED_DEFERRED_MAX` is tightened from 128 to 32 slots, cutting
  ~105 KB of embedded struct footprint on `tp_nested_backend`.

## Keys and Meta-mouse (0.9.20)

A nested desktop asks its parent for the keys with
`zwp_keyboard_shortcuts_inhibit_manager_v1`, one inhibitor for each output
window, so Meta works inside it as on the real desktop. A parent without that
protocol is used as before. The inhibitor counts while its window has the
keyboard, and never while the parent is locked.

A `tam-pane` parent then passes on keys, and leaves Meta-drag and Meta-wheel
alone while the pointer is over that window. A bar, a panel or another window
keeps its bindings. VT switching and the emergency quit
(Ctrl+Alt+Shift+Backspace) still come first, and with
`focus_follows_mouse` the pointer on another display takes the keyboard out.

`WLR_WL_OUTPUTS` sets the initial number of parent windows. Zero lets
a test attach outputs later. The default is one. Invalid, negative or
overflowing counts fall back to one before the backend starts.
