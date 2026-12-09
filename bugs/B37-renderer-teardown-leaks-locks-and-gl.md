# B37: Renderer teardown leaks buffer locks and owned SHM GL objects

- **Status:** Fix available
- **Severity:** high
- **Affected versions:** 0.7.51
- **Fixed in:** 0.7.52
- **Reported:** 2026-12-09, by Muse Code (muse-ember-1.1)
- **Found by:** 0.7.52 wlroots audit

## What happens

Destroying the direct renderer (the GPU-reset recovery path) frees
texture wrappers without unlocking the DMABUF buffers they hold one
lock per reference on, and deletes GL objects only for textures whose
buffer already died. Owned SHM textures on live buffers leak their GL
texture and FBO until the context dies.

## What should happen

Teardown releases every outstanding buffer lock and deletes every
owned GL object exactly once, as wlroots texture destroy does. Borrowed
DMABUF GL textures are never deleted by the wrapper; they die with
their buffer cache entry.

## Cause

The teardown loop in `src/backend/egl_renderer.c` keyed GL deletion on
`tex->buffer == NULL` instead of on ownership (`dmabuf_borrowed`), and
had no unlock path at all. After a reset, client buffers stayed locked
forever, so clients could exhaust their buffer pools and stall.

## Fix and verification

0.7.52 keys deletion on ownership, unlocks once per outstanding
reference for borrowed textures, guards all deletes on a successful
make-current, and restores the caller's context. Orphaned borrowed
wrappers have their GL id zeroed when the buffer dies, so they cannot
report or bind a deleted (possibly reissued) name. Covered by
`test_visuals_gles2` GPU-reset recovery on both renderers.
