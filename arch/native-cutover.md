# Native compositor cutover

## Event dispatch

The compositor drives one outer `tam_loop`. IPC sockets, shutdown signals,
idle power policy, layout, shared window presentation, Lua hook delivery,
reload, and renderer recovery register there. KMS and libinput readiness,
logind, nested display traffic, hotplug, headless frame timing, and
deferred presentation also run on that loop. The live protocol server
and wlroots output scheduling still use the legacy Wayland loop. Its
aggregate fd feeds the fd phase of `tam_loop`, before compositor jobs.
A surface commit can therefore queue layout and send the resulting
configure in the same turn. The outer loop drains legacy idle work before sleeping and flushes
client replies after dispatch.

Backends keep their descriptors and unwatch them before close. The
compositor keeps the loop alive through backend and logind teardown.
Headless output commits arm a one-shot frame timer and queue presentation
after commit state has been applied. KMS defers resume until logind has
finished dispatching and rearms the 100 ms retry while DRM master is
unavailable. The nested backend drains buffered replies in a deferred
job after a synchronous pump, since those replies may never trigger
another readable notification.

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
at `42c5c04d`. Surface-coordinate damage is clipped to the logical bounds.
Buffer-coordinate damage conservatively redraws the whole affected leaf.

The scene operation consumes SHM in one primary leaf per native surface.
The role host must own leaf placement, subsurface stacking, and teardown.
The interoperability test uses a real client and EGL and verifies that
reusing a released SHM buffer preserves the old frame until the next attach.

## Remaining integration

The public socket moves after the live role hosts apply native surface
transactions to their scene trees and backend completion resolves native
presentation samples and lock tokens. The native hosts also need output
membership and input focus. The final part of the cutover removes the
legacy event-loop watch, backend adapters, and XKB bridge, then checks
production linkage and reruns the
[headless presentation comparison](../perf/PR16-backend-dispatch.md) against
0.8.13.
