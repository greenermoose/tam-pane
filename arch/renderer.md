# Direct EGL/GLES2 renderer

The current interface is `tp_hw_renderer` in the [native platform](platform.md).
`visuals.c` manages shader programs and GL resources, `visuals_draw.c`
draws primitives and blur, and `visuals_frame.c` composes layers and
submits the frame. The plain path uses `backend/scene_paint.c`.

## Original integration and subsequent changes

References below to wlroots types and renderer switches describe the
migration. The production build now uses the native renderer exclusively.

Decision (2026-12-09, P6 0.7.51; flip in 0.7.52): tam-pane owns
its Mesa EGL/GLES2 renderer behind the existing `wlr_renderer` seam.
0.7.51 was opt-in through `TAM_PANE_RENDERER=tam-egl`; 0.7.52 flipped
the default to it after `bosgame` hardware acceptance (boot
`d881cd60`, startup `total=596.1ms`, Fred-confirmed live pass).
P6 0.7.54 retired the wlroots GLES2 fallback: `TAM_PANE_RENDERER=tam`
is rejected like `wlr`, renderer construction is unconditional, and
the shared accessors in `include/tam-pane/renderer.h` are ours-only
and fail closed. A native `tp_*` renderer API waits for the 0.7.56
backend interfaces, so the renderer still implements
`wlr_renderer_impl`, `wlr_texture_impl`, and `wlr_render_pass_impl`
(the transition shim the roadmap names). Callers in `scene.c`,
`visuals.c`, `visuals_anim.c`, `capture.c`, and `cursor.c` needed no
structural change for the fallback removal itself; the swapchain and
allocator changes below are the structural work of 0.7.54.

## Files

- `src/backend/egl_platform.c`: EGL display/context creation and
  DMA-BUF format/modifier queries. Platform order follows wlroots
  0.20 `render/egl.c`: EGL device platform for the backend DRM fd,
  then GBM platform, then surfaceless when there is no DRM fd
  (headless tests). Device matching resolves the fd's
  `/proc/self/fd` path, enumerates every node of the same DRM device
  through `/sys/class/drm/<node>/device/drm/`, and accepts a match on
  the primary or the render name (0.7.52, B38) — the same any-node
  rule wlroots gets from libdrm, with no libdrm link. A failed
  device-query fails display init, as in wlroots, so the
  software-device refusal cannot be bypassed. A failed device-platform
  attempt resets device and format-set state before the GBM retry.
- `src/backend/egl_renderer.c`: renderer ops, shaders (linked once
  at creation), the per-buffer GL cache, the software-rendering
  refusal on real DRM fds, and the shared accessors above.
- `src/backend/egl_texture.c`: texture import/update/readback.
- `src/backend/egl_pass.c`: render pass and matrix helpers.
- `src/backend/egl_format.c`: the DRM-to-GL format table and stride
  rules. All listed formats are packed, one pixel per block, so the
  rules are small switches instead of wlroots' generated
  format-info table.
- `src/backend/egl_internal.h`: the shared structs. It defines
  `WLR_PRIVATE` empty (as wlroots builds itself) so `impl` and
  `addons` fields are reachable with identical layout.

## Reading rendered pixels

Pixel queries and shared-memory screen captures read directly rendered
DMA-BUFs through the EGL framebuffer. On virgl, a GBM mapping can
succeed and still return black for the image just drawn. Shared-memory
targets and software shadow copies already have current CPU pixels, so
they keep the mapping path.

## Context discipline

EGL current state is thread-global. Every public operation makes
our context current, saves the previous state, and restores it:
begin-pass/submit, texture import and readback, buffer teardown,
and renderer creation. Visuals enter/leave (`tp_visuals_egl_enter`)
does the same around its own draws while no pass is open, exactly
as before. A pass is one such operation; nested passes keep
wlroots' subset rule (submit the inner pass before using the
outer again). Renderer creation requests a lose-context-on-reset
context when the driver offers it, and begin-pass checks the
graphics reset status and emits the renderer's `lost` signal, which
`server.c` GPU-reset recovery already handles (destroy and recreate
renderer and allocator).

EGL gives every renderer in the process the same display for the same
device, and `eglTerminate` ends it for all of them. So `egl_platform.c`
counts the renderers that use each display and terminates it after the
last one (B62). After a reset the new renderer is created before the old
one is destroyed, so the display stays open throughout. The display
closes before its GBM device is destroyed, because it uses the device.

## Buffer and texture cache (the data-structure choice)

Wlroots caches GL objects per buffer in a `wl_list` behind a
`wlr_addon`, and creates a fresh texture wrapper per
`texture_from_buffer` call, uploading SHM contents every time.
0.7.51 keeps the per-buffer cache (DMABUF buffers own an EGLImage
plus renderbuffer/FBO/texture; SHM target buffers own a
texture/FBO pair) and adds a cached texture wrapper per buffer:

- A cache hit returns the same wrapper with its refcount bumped.
  `wlr_texture_destroy` drops one reference and frees GL resources
  only at zero. DMABUF wrappers borrow the buffer's GL texture and
  hold one buffer lock per returned reference; SHM wrappers own
  their GL texture and re-upload on every hit, so a reused buffer
  never paints stale pixels. This removes the per-frame
  create/destroy churn in `scene.c` and `visuals.c` without
  changing upload cost.
- When a buffer dies first, its addon nulls the wrapper's buffer
  pointer; an orphaned SHM wrapper stays valid until its last
  reference drops (this is the `wlr_texture_from_pixels` case,
  whose temporary buffer is dropped immediately).
- Renderer teardown detaches wrappers from the cache before
  freeing them, then frees buffers. Order matters: freeing a
  wrapper that the cache still names corrupts the heap on the
  next buffer teardown (found by the GPU-reset pixel test).

A hash map was rejected: live buffers number in the tens
(swapchain plus mapped clients), so the list walk is negligible
and destroy ordering stays simple.

## Render targets, including SHM

DMABUF targets render through a renderbuffer-backed FBO from the
EGLImage, as in wlroots. Data-pointer (SHM) targets — headless and
nested output buffers when the allocator falls back to SHM —
render into a cached GL texture/FBO and are read back into the
buffer on pass submit. That is the whole "software SHM renderer"
need for 0.7.51: no CPU rasterizer, because the GLES2 renderer
already covers SHM sources by upload. Since 0.8.13, internal draws use [native clips](region.md). The EGL
pass also accepts borrowed Pixman clips through its wlroots callback ABI.

### Software renderers draw in ordinary memory (0.8.54)

With `llvmpipe` or `softpipe` the processor draws every pixel. It writes
display memory quickly but reads it very slowly, and blending reads each
pixel it draws over. On a GeForce 9400M, one blended 1280x800 redraw took
572 ms there and 13 ms in ordinary memory.

So each DMABUF target gets an ordinary-memory twin, `shadow_fbo`. A pass
draws into the twin and remembers the rectangles it drew. Submit copies
those into the buffer with `glReadPixels`, which also waits until the
drawing is finished, so the display never gets a half-drawn frame. Damage
tracking does not change: each buffer has its own twin with the same
history.

- The buffer is mapped once, by its DMA-BUF fd, for as long as it lives.
  Do not map it through GBM for each copy. Showing a buffer closes the GEM
  handle GBM maps by, and every copy after the first showing would fail.
  `tests/test_shadow_target.c` covers this.
- A buffer that cannot be mapped is drawn into directly, as before.
- Reads still use the buffer itself (`tp_buffer_get_fbo`).
- The cost is one screen of memory per swapchain buffer in use.
- `TAM_PANE_SHADOW=0` turns this off. `TAM_PANE_SHADOW=verify` reads every
  copy back and logs wrong pixels. It is slow.

Headless sessions with software drawing use SHM buffers, which are ordinary
memory already. They cannot show what drawing into display memory costs.

### Drawing order

The pass draws immediately in add-texture/add-rect (wlroots does
the same while it holds the context current) instead of
accumulating an op list: paint order is already fixed by the
scene walk, and accumulation would need texture lifetime tracking
for no gain. Vertex batches are a 32-quad heap array inside the
pass struct, not wlroots' 4 KiB stack array.

## Deliberately omitted in 0.7.51

- Render timers: `render_timer_create` returns NULL; callers fall
  back (presentation timing uses its CPU path).
- Syncobj timelines: `features.timeline` is false, wait/signal
  timelines are ignored with a debug log. No tam-pane caller sets
  them.
- Renderer color-transform features: both input and output remain
  false, as in wlroots' GLES2 renderer. Night light and client
  gamma apply at the KMS GAMMA_LUT through the pending-gamma side
  channel below, not through renderer transforms.
- `GL_KHR_debug` logging and `EGL_IMG_context_priority`: cosmetic
  on our drivers; shader and link failures still log through
  `tam_log_error`.
- `WLR_EGL_NO_MODIFIERS`: modifiers are always queried.

## 0.7.52 audit fixes

The pre-flip audit against wlroots (0.21 clone, 0.20 headers)
confirmed the pass, matrices, shaders, format table, and DMABUF
query logic are faithful ports. It found and 0.7.52 fixes:

- Teardown (B37): borrowed textures unlock once per outstanding
  reference and never GL-delete (their GL dies with the buffer
  cache); owned SHM textures always GL-delete. All deletes are
  guarded on one successful make-current, and the caller's context
  is restored. Orphaned borrowed wrappers report no GL id.
- Device matching (B38): sysfs sibling enumeration replaces string
  surgery for render node paths; matching accepts any node.
- Holder safety (B39): the cursor records its texture's renderer
  itself instead of dereferencing a wrapper the old renderer freed.
  The shared-wrapper ownership contract is stated in
  `egl_internal.h`. Scene paint now also holds owned textures until
  after pass submit, matching the accumulative pass contract.
- SHM readback (B40): `tp_renderer_readback_buffer` flushes SHM
  targets after visuals' direct-GL draws, which bypass pass submit.
- Small parity items: cached external textures no longer fail on a
  stale GL error; `preferred_read_format` reports INVALID until a
  bind succeeds; alpha for formats outside the GL table follows
  wlroots' opaque-list rule; shader locations are validated at
  creation; unknown-proc and stride-overflow guards fail cleanly;
  server GPU-reset recovery re-arms its lost listener when recreation
  fails so recovery retries.
- Capability honesty: the renderer advertises
  `DMABUF|DATA_PTR|SHM` render-buffer caps (it accepts data-pointer
  targets), and the allocator fallback creates the wlroots SHM
  allocator directly when autocreate finds no compatible branch.
  Without both, SHM-only nested outputs could not start rendering
  once this renderer became the default.
- Paused sessions (B41): frame events arriving while the VT is
  inactive no longer paint or commit; the KMS backend refuses
  commits while paused by design, and the attempt only produced
  misleading "frame commit failed" warnings.

Still omitted, by the 2026-12-08 decision: explicit-sync fence procs
and the syncobj manager. Implicit sync covers our producers; no
in-tree caller supplies timelines. Revisit only with a real client
that requires explicit sync.

## Swapchain, allocator selection, and pending gamma (0.7.54)

Three more wlroots subsystems retired here, each behind the existing
`wlr_allocator`/`wlr_buffer`/`wlr_output` transition types. Native
`tp_backend`/`tp_output`/`tp_buffer` interfaces remain 0.7.56 scope.

**Swapchain (`src/backend/swapchain.c`).** `tp_swapchain` embeds by
value in the per-monitor scene state (capture and freeze use a
caller-owned instance) instead of wlroots' heap `wlr_swapchain` with
its allocator-destroy listener: the server owns the allocator, and
teardown finishes chains before it (scene state finish, before the
allocator is destroyed on GPU reset; a chain whose allocator changed
drops its slots at the next configure). Acquire starts at a rotating
cursor and prefers an existing free buffer, allocating only when
none is free; steady-state rotation is O(1) instead of wlroots'
scan from slot 0. Slot count (4), lazy allocation, and release
signalling match wlroots. `tp_swapchain_configure_output` mirrors
`wlr_output_configure_primary_swapchain`: reuse on size+fourcc
match, otherwise intersect render and display formats, test one
acquired buffer with `wlr_output_test_state`, retry with the
implicit modifier only, and leave the old chain untouched on
failure. Format copy/intersect are local reimplementations (wlroots
keeps them private); `wlr_renderer_get_render_formats` is exported
by libwlroots but declared only internally, so swapchain.c declares
it with the same precedent as the old SHM allocator declaration.

**Allocator selection.** Deterministic, no probing: a DMABUF fd
(backend first, then renderer) selects the GBM allocator; otherwise
our own SHM allocator (`src/backend/shm_allocator.c`). Wlroots'
autocreate order (GBM with fd reopen, SHM, DRM dumb, udmabuf) needs
libdrm reopen semantics tam-pane deliberately does not have. SHM
buffers are memfd-backed and `MAP_SHARED`, so the data-pointer view
and the `get_shm` fd alias one storage, as nested output import
requires. Supported formats are the packed single-pixel-block set
with overflow-checked stride and size; anything else refuses.

**Color transforms (`src/color_transform.c`, `tp_backend_set_pending_gamma`).**
Wlroots carries five transform kinds plus LCMS2 and pipelines;
tam-pane only ever builds 3x1D LUTs and evaluates them onto KMS
gamma grids, so `tp_color_transform` is exactly that: header plus
three ramps in one allocation, refcounted, with wlroots-bit-exact
evaluation (golden vectors in `test_color_transform`, including
wlroots' float position and division rounding) and a bulk uniform
resample that shares one index per sample across channels. Kelvin
construction fills ramps in place (one allocation where wlroots
needed five). Because `wlr_output_state` carries `wlr_color_transform`
pointers, which no longer exist here, gamma reaches the KMS backend
through a per-output pending slot instead: the committer pushes a
transform (or NULL to clear), the backend stages it on the next
test/commit, and the committer clears it after the attempt. Night
light keeps its serial gating and gamma-free retry; client gamma
ramps are read from the public `wlr_gamma_control_v1` table.

## Damage and layout hardening

- `tp_damage_ring_rotate` skips the unions when current damage is
  empty (the idle case): the outgoing buffer's damage is then just
  its slot, and other slots do not change. Same results, less
  region work per flip. See `arch/data-structures.md`.
- The dwindle client-to-leaf back-pointer was considered and not
  done: arrange already coalesces to one pass per idle, window
  counts are in the tens, and the find cost is not measurable
  against paint. Revisit only with counts that say otherwise.

## Reference drift

We link wlroots 0.20.2 and read the clone at `~/Code/wlroots/`
(0.21.0-dev). The renderer interfaces differ only in const
correctness (`gles2.h`) and a syncobj wait field, so the 0.21
structure applies to 0.20. Code compiles against the installed
0.20 headers only.

## EGL/GLES2 state cache, unit-quad VBO & fast readback (0.7.58)

Targeting 2008–2018 laptop iGPUs (Intel Gen4–Gen9 `crocus`/`iris`,
AMD `radeonsi`) under a 4 GB shared-RAM ceiling:

- **GL state cache (`src/backend/egl_pass.c`):** `tp_egl_render_pass`
  tracks `active_program`, `blend_state`, `active_target`, and
  `active_tex`, eliding redundant `glUseProgram`, `glEnable/Disable`,
  and `glBindTexture` calls between draws and unbinding once on
  `pass_submit`. Attribute `pos` is bound to location `0` at link
  time, sampler `tex` is set to `0` once at link time,
  `glActiveTexture(GL_TEXTURE0)` runs once per pass, and
  `tp_egl_texture.last_filter` skips redundant `glTexParameteri`
  sampler-state dirties.
- **Static 32-byte unit-quad VBO & closed-form projection:** A
  4-vertex `GL_TRIANGLE_STRIP` VBO created once at renderer init
  handles unclipped draws (and single-full-rect clips) with zero CPU
  vertex writes and zero Mesa client-array upload-buffer copies.
  Clipped draws precompute `inv_w`/`inv_h` once per call, and
  `set_proj_matrix` uses the 4-mul / 2-add closed form instead of
  three 3×3 matrix multiplies.
- **Single-call SHM readback & collapsed upload:** Both
  `tp_buffer_readback_current` and `texture_read_pixels` use a single
  `glReadPixels` call when `stride == width * bpp` or when
  `GL_NV_pack_subimage` (`GL_PACK_ROW_LENGTH_NV`) is supported,
  replacing row-by-row loops (up to 1080 calls/frame). First SHM
  upload collapses into one `eglMakeCurrent` + `glTexImage2D(..., data)`.
  Cached DMABUF hits skip `tp_buffer_resolve()` and `external_only`
  hits skip `eglMakeCurrent`. `tp_renderer_readback_buffer` reads
  back directly under one `eglMakeCurrent` without allocating a
  `tp_egl_render_pass`.
