# R4: independent code review of tam-pane 0.7.56

- **Date:** 2026-12-09
- **Reviewer:** Antigravity CLI, Gemini 4 Neon (Medium)
- **Revision:** a2dbe0a (dev), P6 through 0.7.56
- **Scope:** all first-party backend, renderer, scene, cursor, layout,
  swapchain, allocator, color-transform, nested wire, and KMS code in
  `tam-pane` and `libtam` (`libtam-kms.a`), checked against wlroots
  0.20/0.21 (`~/Code/wlroots`). Goals: correctness, memory safety,
  and outperforming wlroots on 2008–2018 laptop hardware under a 4 GB
  shared-RAM ceiling with modern Linux kernels and latest Mesa drivers.

## Summary

R4 verified P6's substantial progress through `0.7.56` (where
`tp_swapchain`, `tp_color_transform`, `tp_backend_registry`, and
`nested_wire` already improve structurally on wlroots) and identified
15 correctness/memory-safety findings plus 4 major hardware-efficiency
gaps (E5–E8) targeting 2008–2018 laptops with 4 GB RAM.

The work lands in three milestones before `0.8.1`:
- **`0.7.57`**: all R4 correctness, lifetime, protocol, and atomic-KMS
  hardware-guard fixes.
- **`0.7.58`**: lazy front-to-back opaque occlusion culling, blend-mode
  elision, per-node texture caching, damage coalescing, and the direct
  EGL/GLES2 state/VBO/readback fast path (E5, E6).
- **`0.7.59`**: zero-allocation KMS pageflip, atomic hardware cursor
  planes, fullscreen direct scanout with negative FB poison cache, and
  backend RAM/CPU trims (E7, E8).

## Findings

### Correctness & Memory Safety (fixed in `0.7.57`)

1. **Child backend self-destruction UAF/double-free (`src/backend/tp_backend.c`) — High.**
   `tp_backend_registry_add` did not attach a `destroy` listener to
   `wlr->events.destroy`. When a child backend self-destructed (e.g.
   `nested_wire.c` disconnect), `tp_backend_registry_destroy` unlinked
   from freed signals and double-freed.
   **Fix:** attach `destroy_fwd` listener per entry; unlink and zero `e->wlr` on child destroy.

2. **Nested roundtrip callback type confusion (`src/backend/nested_wire.c`) — High.**
   On send/flush/timeout failure in `tp_nested_wire_roundtrip`, `cb_id`
   stayed in `backend->wire` with `data = backend` after `sync_id` was
   cleared, so a late `wl_callback.done` cast `tp_nested_backend *` to
   `tp_nested_output *`.
   **Fix:** remove `cb_id` from `backend->wire` whenever `!backend->sync_done` and always clear `sync_id`.

3. **Nested `dispatch_remote` UAF (`src/backend/nested_wire.c`) — High.**
   Reading `backend->destroying` after `tp_nested_wire_dispatch` could
   dereference freed memory when a wire event triggered `backend_destroy`.
   **Fix:** track `dispatch_depth` on `tp_nested_backend` and defer `free(backend)` until `dispatch_depth == 0`.

4. **SHM GL texture leak and live-texture corruption (`src/backend/egl_renderer.c`) — High.**
   `tp_buffer_destroy` unconditionally zeroed `cached_texture->tex` even
   for owned SHM wrappers, leaking the GL texture name and corrupting
   any still-referenced `wlr_texture`.
   **Fix:** only zero `cached_texture->tex` when `dmabuf_borrowed` is true.

5. **Multi-monitor damage storm (`src/backend/scene.c`) — High.**
   `tp_scene_damage_layout_box` and `on_output_damage` never clipped
   transformed damage to `(0, 0, output->width, output->height)`,
   scheduling redundant frames on unaffected monitors. Also added 1px
   fractional-scale expansion.
   **Fix:** intersect with output bounds before adding damage or scheduling a frame.

6. **Cursor mixed-DPI scaling, seam clipping, warp bounds & detach leak (`src/backend/cursor.c`) — Medium.**
   Mixed-DPI outputs rendered cursors in buffer-pixel space rather than
   output-scaled logical space; hotspot-only visibility clipped cursors
   at monitor seams; `tp_cursor_warp` used `>` instead of `>=` and
   skipped `layout_contains_point` when `ref == NULL`; `attach_output_layout(NULL)`
   leaked output slots; `set_surface` sent spurious leave/enter on
   hotspot updates; `src_box` and surface transform were omitted.
   **Fix:** scale size and hotspot by `output->scale`, use box
   intersection for multi-monitor visibility, add `output->events.commit`
   listener and fractional/preferred scale notices, and clean up slots on detach.

7. **Nested protocol & resource hygiene (`src/backend/nested*.c`) — Medium.**
   `damage_buffer` sent unconditionally regardless of `wl_compositor`
   version; `wp_fractional_scale_v1` dropped without sending `destroy`;
   deferred ring OOM left raw receive-buffer pointers and `backend_destroy`
   leaked queued payloads/fds; send failures left dangling wire map
   entries; pointer motion divided without `w/h > 0` check; `shm`
   dimensions unchecked; `viewporter`/`fscale_mgr` global removal dead.
   **Fix:** all resolved in `0.7.57`.

8. **EGL platform, texture & pass hardening (`src/backend/egl_*.c`) — Medium.**
   Poisoned `external_only` texture on failed `glEGLImageTargetTexture2DOES`;
   `eglTerminate` called without `EGL_KHR_display_reference`; stale
   display flags/procs carried into GBM fallback; unchecked `n_planes`;
   `events.lost` emitted before restoring EGL context; foreign context
   clobbered on failed `make_current` during destroy; missing `tex == 0`
   and `stride/bpp` guards; `GL_OES_EGL_image`-only DMABUF proc load;
   `tp_egl_dup_drm_fd` primary-node fallback.
   **Fix:** all resolved in `0.7.57`.

9. **Swapchain, allocator & color-transform edge cases (`swapchain.c`, `gbm_allocator.c`, `shm_allocator.c`, `color_transform.c`) — Medium.**
   Empty modifier intersection silently fell back to implicit modifier;
   struct-copy of `tp_swapchain` could leave intrusive `release`
   listener pointing at stack; `gbm_bo_map` missed `MAP_FAILED` and
   `DRM_CAP_PRIME` check; `shm_allocator` missed `EINTR` retry and
   `F_SEAL_SHRINK`; `color_transform` had `NaN` UB.
   **Fix:** all resolved in `0.7.57`.

10. **Scene node, `xdg_output`, `output_layout`, `tp_output`, `geom.h` — Medium.**
    `tp_scene_node_reanchor` / `tp_scene_buffer_anchor` missed damage;
    `bounds_at` skipped 90°/270° swap when `dst_w/dst_h == 0`;
    `xdg_output` aborted on removed output and leaked `global` on layout
    destroy; `output_layout_adjacent_output` picked 0×0 outputs at
    distance 0; `tp_output_find_mode` signed refresh overflow;
    `tp_rect_inset` shifted clamped 1×1 rect outside small boxes.
    **Fix:** all resolved in `0.7.57`.

11. **Atomic-KMS 2008–2018 hardware guards & VT-switch safety (`libtam-kms.a`, `kms_*.c`) — Medium.**
    Unprobed `DRM_CAP_ADDFB2_MODIFIERS`; empty `primary_formats` without
    `IN_FORMATS`; missing `ARGB8888 → XRGB8888` opaque primary-plane
    substitution; missing `drmModeGetCrtc()->gamma_size` fallback;
    reentrant `wlr_output_send_frame` in `attempt_resume_restore`;
    destructive fallback on transient `EBUSY` during resume; unchecked
    `ENODEV`/hangup in `on_drm_readable`; missing `presented = false` on
    superseded `pending_buf`; R4 ladder attempt 2 scaling mismatch.
    **Fix:** all resolved in `0.7.57`. `libtam-kms.a` stays atomic-only
    by design (documented in `arch/backend.md`).

### Efficiency Gaps vs wlroots (for 4 GB / 2008–2018 Laptops)

- **E5 (`0.7.58`):** Lazy front-to-back opaque occlusion culling,
  `BLEND_MODE_NONE` elision, conditional background clear, per-node
  cached textures, single-pixel rect fast path, and damage-ring
  20-rect coalescing.
- **E6 (`0.7.58`):** GL state cache, static 32-byte unit-quad VBO,
  closed-form projection matrix, single-call SHM readback
  (`GL_NV_pack_subimage`), collapsed single-`eglMakeCurrent` SHM
  upload, and cached DMABUF fast paths.
- **E7 (`0.7.59`):** Zero-allocation KMS pageflip (scratch request +
  O(N) stack property grouping in `libtam-kms.a`), atomic hardware
  cursor planes, and fullscreen direct scanout with negative FB poison
  cache.
- **E8 (`0.7.59`):** Backend RAM & CPU trims (single-backend fast path,
  targeted `tp_buffer_resolve`, persisted 64-mode `tp_output` snapshot,
  O(1) nested addon buffer cache, compact deferred ring).

## Limits

Live DRM, hardware cursor plane, direct scanout, and VT-switch checks
require hardware runs on `bosgame` (and 4 GB laptop targets) after the
automated and ASan/UBSan gates pass.
