# Native compositor cutover

## Event dispatch

The compositor drives one outer `tam_loop`. IPC sockets, shutdown signals,
idle power policy, layout, shared window presentation, Lua hook delivery,
reload, and renderer recovery register there. The live protocol server and
some backend sources still use the legacy Wayland loop. Its aggregate fd
feeds the fd phase of `tam_loop`, before compositor jobs. A surface commit
can therefore queue layout and send the resulting configure in the same
turn. The outer loop drains legacy idle work before sleeping and flushes
client replies after dispatch.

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

## Remaining integration

The public socket moves when the scene consumes applied native surface
transactions and the backend completion path resolves native presentation
samples. That boundary also has to carry output membership and input
focus. The final part of the cutover removes the legacy event-loop
watch, backend adapters, and XKB bridge, then checks production linkage
and measures desktop frame workloads against 0.8.13.
