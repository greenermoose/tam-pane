# Native compositor cutover

## Public display in 0.8.23

The native display owns the public listener on all backends. The selected
socket name is exported through `WAYLAND_DISPLAY` before autostart and
used to derive the IPC path. The native listener can start with no
output and publishes one when the backend supplies it.

Native XDG toplevels use the same managed client, rules, focus stack, tag
visibility, and layout pipeline as the wlroots fixtures. The managed window
hosts the native content and popup trees. Size changes defer first content
until the client commits an acknowledgement. Secondary output copies retain
native surface identity for input, output membership, and presentation.
Layer reservations update each monitor's usable area before its next
layout pass. The private fixture integrations below describe how the
protocols were wired before the public transition.

Locker and capture launches adopt their socketpair on the native display.
The locker grant is reserved at launch and expires with that connection.
Ordinary and security-context listeners grant neither role. Registry
advertisement and binding use the same credential and role checks.

The scene keeps compositor-owned SHM snapshots after release. For a
same-sized replacement, it refreshes the cached texture with the new
snapshot and recreates the texture if the upload cannot reuse it.
Untransformed, unscaled SHM buffer damage stays clipped to the damaged
rectangles.

## Event dispatch

The compositor drives one outer `tam_loop`. IPC sockets, shutdown signals,
idle power policy, layout, shared window presentation, Lua hook delivery,
reload, and renderer recovery register there. KMS and libinput readiness,
logind, nested display traffic, hotplug, headless frame timing, and
deferred presentation also run on that loop. Output damage coalesces a
deferred frame request unless the backend already has one pending. The
production compositor dispatches only `tam_loop`. The legacy integration
fixture still watches and drains its Wayland loop to serve test clients.
Backend output objects still carry the legacy event loop for their ABI.

Backends keep their descriptors and unwatch them before close. The
compositor keeps the loop alive through backend and logind teardown.
Headless output commits arm a one-shot frame timer and queue presentation
after commit state has been applied. KMS defers resume until logind has
finished dispatching and rearms the 100 ms retry while DRM master is
unavailable. The nested backend drains buffered replies in a deferred
job after a synchronous pump, since those replies may never trigger
another readable notification. A readable event can also generate new
requests, such as binding a pointer when the host announces a seat
capability. The dispatch tail flushes queued requests in the same turn.
It watches writable readiness only while the send queue is blocked.
The dispatch and flush paths in the wlroots nested backend
(`backend/wayland/backend.c` at `42c5c04d`) served as a reference.

IPC watches keep the caller's fd and change the event mask in place.
Writable readiness is enabled while output is queued. Each fd is unwatched
before close. Compositor jobs coalesce by callback and owner. Hook-induced
events use a one-shot timer between batches, so a cascade gives other
sources a chance to run. Shutdown blocks its signals before EGL or the
backends can start threads, and reads them through the loop.

The dispatch stall check starts at the loop's post-poll timestamp. Time
spent waiting for input or damage does not count toward that diagnostic.

## SHM attachments

The native surface API can pass a current SHM attachment to an upload
visitor and release the surface's use after the visitor succeeds. The
attachment keeps a metadata reference for subsequent commits without a
new attach. This separates the client's right to reuse the pixels from
the surface's geometry and mapping state.

A failed visitor leaves the attachment busy. Reattaching the same buffer
creates a fresh use, and other outstanding uses still delay release.
After release the renderer must use its own image. Recovery must not
re-read any pixels the client may have modified. This follows the
release-after-upload behavior in wlroots' `types/wlr_compositor.c` at
`42c5c04d`, while preserving the native server's applied-state model.

## Scene buffers

A native surface's applied attachment counter advances on every attach,
including the reuse of a buffer object. The scene keeps its buffer across
metadata-only commits. For SHM, the scene copies the active pixels into
packed, compositor-owned rows before releasing the attachment. EGL can
then upload from the copy, including after renderer recovery. This adds a
CPU copy per attachment and needs measurement after the live socket moves.

For DMA-BUF, the scene holds a native buffer lock for as long as the scene
buffer, its imported texture, or scanout retains it. The remaining renderer
and backend ABI uses a `wlr_buffer` view of that storage. Logical bounds and
the native input region drive hit testing. The viewport follows the
scale and inverse-transform order in `wlr_surface_get_buffer_source_box`
at `42c5c04d`. Without a crop, the source rectangle is the full raw buffer.
Comparing source rectangles catches a change in sampling when the buffer
size changes underneath a fixed viewport destination. A geometry or
sampling change damages the old and new leaf bounds. With stable geometry,
surface-coordinate damage is clipped to the logical bounds.
Buffer-coordinate damage conservatively redraws the whole affected leaf.

The scene operation consumes SHM in one primary leaf per native surface.
The role host must own leaf placement, subsurface stacking, and teardown.
The interoperability test uses a real client and EGL and verifies that
reusing a released SHM buffer preserves the old frame until the next attach.

## Native role placement

The private native display adopts a connected client on the headless
compositor's existing loop. The placement output supplies popup constraints and its layer reservations
move the private toplevel root to the usable area's origin. The public display
uses its existing layout and input policy.

Each native surface has one primary scene buffer in a persistent content
tree. XDG geometry shifts the content tree, while popups live above it
in the parent role's outer tree. For subsurfaces, the host reads the
applied child list bottom to top and stacks the children around the
parent's buffer. A synchronized commit never publishes its pending
position, order, or content ahead of the parent transaction. An
unmapped parent disables its descendants. The wire server reports
subsurface unlink immediately, so the host can park the subtree even
when the parent makes no further commits. Parking keeps already-uploaded
SHM available while its surface lives and preserves the renderer
association for reset-safe cleanup. Surface destruction removes
its scene nodes and releases their buffer and texture references.
Shutdown destroys the native display while the scene, renderer, and
event loop can still process those callbacks.

The headless integration check captures the normal compositor output
and verifies pixels for both shell roles, nested popups, subsurface
ordering, unmap, remap, and resource teardown.

## Native outputs and seat

The private server publishes core and XDG output state from committed
monitor and layout geometry. One wire identity follows each logical output
through mode, scale, position, and temporary power changes. Removal sends
surface leaves before withdrawing the global. The private toplevel root
uses its placement output until that output disappears, then uses the
first active monitor in the compositor's list. Explicit layer roles
follow their bound output.

Scene updates coalesce output membership after applied commits, including
subsurface transactions. Enabled leaves enter each output they intersect
and take the highest intersecting scale. Toplevels and layer surfaces
receive a placement hint before their first configure. Native cursor
membership follows the rendered cursor box.

The native seat uses the compositor's input events and resolved scene hits.
Pointer grabs retain a visible pressed target through the final release.
Click focus uses the owning window or an eligible layer. Popup grabs and
exclusive layers take precedence. Native keyboard focus leaves the public
keyboard seat and restoring public focus uses the existing focus policy.
The native seat receives the configured libtam keymap and repeat settings.
The public lock clears native focus until unlock.

The cursor renderer uses the native surface's retained scene buffer, source
crop, logical size, and transform. Named cursors use the existing theme
loader. A client cursor receives frame callbacks while visible.

## Native presentation, lock, and idle

Frame callbacks on visible native surfaces are paced by the highest
refresh output showing the surface. A callback-only commit schedules a
frame even when the surface has no damage.

Visible native content is sampled by the on-screen render paths. Each
output retains its samples until the backend completes the matching
buffer commit. A dropped frame discards its feedback. Captures do not
consume feedback or confirm lock tokens.

The private headless display uses the same compositor lock state as the
public display. Both use the lock layer and the compositor's input gates.
The native locker receives its acknowledgment after a secure frame
completes on each powered output. Temporary power-off keeps the output's
wire identity and clears its requirement until power-on. Output removal
retires its samples before withdrawing the wire object. A disconnected
locker leaves the covers active for a replacement.

Physical input feeds both idle notifiers. Effective inhibition from either
display applies to ordinary idle notices and compositor power timers.
The active native keyboard focus shares the existing shortcut binding gate.

## Native selection and drag-and-drop

The private display enables the existing native data-device stack after the
seat is ready. Clipboard and primary selection share the wire serial ring,
focus offers, and same-UID data-control policy. A live drag hit-tests at the
cursor, including over public surfaces, and feeds motion and buttons into the
native seat. The optional icon sits on an overlay that never takes input and
tracks the pointer plus its committed logical offset. Session lock and source
loss cancel an unfinished drag. A native drag blocks a competing public-seat
drag and focus-follows-mouse while it is active.

## Native desktop shell

The private display enables the existing foreign-toplevel and ext-workspace
stack after the shell. Mapped native toplevels announce on both list
protocols. The host publishes activation, fullscreen, and output membership
from compositor focus and desktop requests, and publishes each output's tag
mask from the live desktop selection. Activate, fullscreen, and close from a
bar client drive native keyboard focus, configure, and close. Workspace
commits toggle tags through the same desktop policy as the public socket.
Session lock suppresses those controls.

## Native output control

The private display enables the existing output-management, power, and
gamma stack after the desktop shell. Each live wire output publishes a
management head with backend modes (custom mode key zero when the
backend has none), layout enablement, and physical power. Configuration
test and apply drive `tp_backend_registry_test_or_commit` and the same
layout membership policy as the public socket. Power requests call
`tp_output_power_set`. Gamma ramps copy into a per-monitor native client
transform that frame commits prefer over the public `wlr_gamma_control`
table and night light; destroying the control restores the baseline.
Headless advertises `TP_GAMMA_LUT_SIZE` when the backend reports no LUT
so Develop can exercise the protocol. Temporary DPMS-off keeps the wire
identity; management disable still removes the output from the layout.

## Native capture

The private display enables the existing screencopy and ext-image-copy
capture stack after lock and idle. Output and mapped toplevel sources
publish buffer-pixel geometry with DMA-BUF targets when the renderer
device matches linux-dmabuf. Capture requests snapshot the live scene
(monitor swapchain or window tree) through the EGL sample adapter for
SHM readback and DMA-BUF copies. Cursor metadata tracks the seat cursor
for paint-cursor and cursor modes. Session lock stops waiting sessions
through the existing wire lock path. The public socket still uses the
wlroots capture managers until the display switch.

## Native text input and input methods

The private display enables the native text-input and input-method
managers. The seat supplies the focused surface's logical origin and the
bounds of the enabled output with the largest visible overlap. Candidate
popups share the scene's overlay layer and receive pointer input while
the editor retains keyboard focus. Scene and output changes refresh
placement.

The private IME grab routes keys only while the private seat owns
unlocked keyboard focus. Handoff and lock suspend the grab and retire
its held keys. Public keyboard enters and releases exclude those keys.

## Adapter retirement in Develop

Production uses native keymap state for physical keys and the parent seat's
modifier updates for nested input. The legacy input fixture compiles its
own XKB keymap. The native seat continues to send `XKB_V1` to clients.

The scene sends native regions for nested output damage and cached EGL
texture refresh. Software cursor damage goes directly to the scene as
an output-local box. Production paint paths for wire surfaces use
`tp_region`. Pixman remains only for legacy fixture surfaces and
renderer callbacks that still cross the wlroots ABI.

Production begins and submits EGL passes through the native renderer.
Legacy protocol managers install only for in-process fixtures; the
production binary links a stub and `TP_NATIVE_PRODUCTION` objects so
those `create_*` symbols stay out of `nm -u build/tam-pane`.

## Completed integration (0.8.29)

`0.8.24` closed the adapter and fixture-split Develop gate with
[headless parity against 0.8.13](../perf/PR20-native-adapters.md).
`0.8.25` fixed dock popup, focus, and redraw regressions from the
first hardware trial, and `0.8.27` prepared hardware acceptance.
`0.8.28` moved scanner output and the Pixman scene and texture adapters
into the fixtures.

`0.8.29` replaced the last output, buffer, allocator, seat and renderer
objects with the [native platform layer](platform.md) and retired the
private `wl_display`. `tam_loop` is the only event loop and libtam-wire
the only Wayland server. Modesets clear their first frame with the
native EGL renderer. The production objects build in `build/prod/`;
legacy branches remain only under `#ifndef TP_NATIVE_PRODUCTION` for the
in-process reference fixtures. Measurements are in
[PR21](../perf/PR21-native-compositor.md), the review in
[R5](../reviews/R5-compositor-ownership-0.8.29.md).

The same release fixed these lifetime and state contracts:

- A parked subsurface no longer keeps a destroyed parent as its
  keyboard owner; destroying a surface clears every borrowed owner.
- A rejected direct-scanout test or commit unlocks the client buffer.
- Client gamma ramps are tracked as dirty output state, submitted once
  and acknowledged on a successful commit; clearing a ramp restores the
  night-light or identity table even when its serial is unchanged.
