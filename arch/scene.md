# Scene nodes

Decision (2026-12-08): a surface node is a leaf to its parent and a tree
only to its own implementation.

The window tree holds compositor decorations and one surface node. Only
the surface implementation writes internal positions. On a commit it
keeps this order: subsurfaces below, the main buffer, subsurfaces
above. The main buffer sits at `-geometry`, so the parent's origin is
the window geometry. Subsurfaces may extend outside that geometry, and
the buffer origin may be negative. The public bounds are the union of
those parts.

The parent walker paints, hit-tests, and damages the leaf as one node.
The implementation expands it. A hit names the particular surface or
subsurface and the coordinates inside it, and it honors that surface's
input region and the internal stacking. A move, reparent, enable,
disable, or stack reorder damages the old union and the new one (disable
and raise damage while the chain is still enabled), and updates output
visibility, scale, opacity, and clip for every buffer inside.

Popups are their own surface nodes, parented by the shell. The default
parent is the window tree, above that window's surface leaf, so a popup
moves with the window and stacks above its own surface. A grabbing
popup may be reparented onto the overlay, which is what layer-shell
popups already do. Subsurfaces stay inside the leaf, because the
protocol fixes their order relative to the parent surface.

After `0.7.31` live xdg, subsurface, and layer-surface trees parent
through the surface leaf, with freeze, lock background, and overlay
chrome on our list. From `0.7.32`, on-screen present syncs `wl_surface`
enter/leave, preferred scale, and frame-done for those leaves (wlroots
scene-surface duties). `0.7.33` fixes disable and stack-reorder
damage so Set Mode tag switches clear the old desktop. From `0.7.34`,
unset/`""` default to `tam`. `0.7.35` also syncs enter and preferred
scale on enable, move, and surface bind — before the first present.
`0.7.36`–`0.7.38` show a new window's chrome (border + empty fill) at
the tiled size immediately, and only enable app content after the size
configure is acked — empty correctly sized frame first, never a
small-then-expand app paint. Shadows stay in the visuals pass. From
`0.7.41`, per-output presentation copies in `src/presentation.c` mirror
the primary tam tree (rects and surface-leaf interiors) onto a slotted
secondary tree with source-box crop and input projection;
desktop-selector runs on the default tam path. From `0.7.43`, the GLES2
visuals pass visits anchored roots: a primary `tp_tree` gets shadow,
blur, rounded clip, and border; live buffers carry viewport `source_box`
from `wlr_surface_get_buffer_source_box`; the whole subsurface tree
(below/main/above) shares the `-geometry` origin; presentation copies
keep their cropped leaves without re-running window effects. From
`0.7.44`, `TAM_PANE_NODES=wlr` and all `wlr_scene_*` dual paths are
retired; layers are slot lists only, present collects anchored leaves,
and output teardown abandons surface membership before destroy (B12).

## Lazy front-to-back opaque occlusion and damage coalescing (0.7.58)

- **Why lazy at paint time (vs wlroots eager visibility):** wlroots
  maintains a persistent `pixman_region32_t visible` on every scene
  node and recomputes visibility on every scene mutation—even when
  multiple mutations happen before a vblank. tam-pane instead computes
  visibility lazily at paint time directly against `buffer_damage` in
  `paint_entries_culled()` (`src/backend/scene.c`), reusing a scratch
  `items[]` array on `tp_scene_output_state` (zero steady-state heap
  allocations).
- **Fill-rate & shared-RAM bandwidth:** Walking collected entries
  top-to-bottom subtracts opaque rects (`a >= 1.0`), opaque
  single-pixel buffers, opaque buffers (`wlr_buffer_is_opaque`), and
  `wl_surface.opaque_region` (shrunk inward by 1 px under fractional
  scale to avoid over-culling seams) from `remaining`. The loop exits
  early as soon as `remaining` is empty, skips the black background
  clear whenever `remaining` is empty, and paints surviving opaque
  items with `WLR_RENDER_BLEND_MODE_NONE` (eliminating framebuffer
  read-modify-write on 2008–2018 iGPUs sharing DDR2/DDR3 RAM).
- **Per-node texture cache & single-pixel fast path:** Non-client
  `TP_SNODE_BUFFER` nodes cache their `wlr_texture` (GPU-reset safe
  via `cached_tex_renderer`), removing per-frame SHM re-uploads and
  `deferred_texture` heap churn. `wlr_single_pixel_buffer_v1` buffers
  paint directly as colored rects with no texture allocation.
- **Damage coalescing & pacing cache:** `tp_damage_ring_rotate`
  collapses fragmented regions over 20 rects to their extents, and
  `tp_surf_track` caches `pacing_output` so frame-done dispatch is
  O(1) per tracked surface.

## Fullscreen direct scanout (0.7.59)

- `try_direct_scanout()` in `src/backend/scene.c` runs before
  `tp_swapchain_acquire()` on `tp_scene_commit_output()`. When no
  gamma change or software cursor is active and the topmost visible
  entry is an opaque, uncropped, transform-matched, fullscreen
  `TP_SNODE_BUFFER` matching the output's dimensions, `tam-pane` tests
  and commits the client buffer directly to KMS, skipping swapchain
  allocation and GLES2 compositing (~1 GB/s shared-RAM bandwidth saved
  at 1080p60 on 2008–2018 laptops). On rejection, KMS's negative FB
  poison cache makes subsequent probes O(1) with zero syscalls, and
  execution falls through to the normal culled render pass.

## Frame collection and SHM uploads (0.8.29)

- **No partial frames.** Collecting the visible leaves into the entry
  list can fail to allocate. The collector then discards the whole list
  and the frame is skipped with full damage kept, so neither direct
  scanout nor painting ever acts on part of the stack.
- **Opaque hints are clipped.** A client's `opaque_region` survives
  resizes, so each rectangle is clipped to the current logical surface
  before it is translated and subtracted from damage. A hint larger than
  the window can no longer stop a neighbour from repainting.
- **SHM storage is reused.** When the previous snapshot is held only by
  the scene node and has the same size, the next commit copies into it
  instead of allocating. Only a single identity-transformed commit's
  damaged rows are copied, and only that box is uploaded with
  `glTexSubImage2D`. A second commit before drawing, a crop, scale or
  transform falls back to a full upload.
- **Presentation feedback** objects link directly into the output's
  sample list; there is no per-sample record.
- **Known cost.** A full-window SHM commit is still copied twice: once
  into compositor storage and once into the texture. wlroots uploads
  straight from the client's mapping, and uses about half the CPU for
  full repaints of a large window ([PR21](../perf/PR21-native-compositor.md)).
  Uploading at commit time and releasing the client buffer afterwards
  is the planned fix.
