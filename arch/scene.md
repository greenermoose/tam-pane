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

## Walking the scene

`backend/scene_node.c` owns links and stacking. `scene_buffer.c` owns buffer
changes. `scene_access.c` walks the lists in paint order and hit-tests in
reverse order. `tp_scene_next_child(parent, previous)` starts at NULL and
follows a sibling link in constant time. Hold the list stable during the
walk. A tree exposes children and a surface exposes its interior.

Presentation copies and the effects pass used to obtain each sibling by
index from the head of a linked list. A pass over k siblings now takes
O(k) link visits instead of O(k²). Matching each source to its secondary
copy still uses a separate linear search. Indexed access remains useful
for assertions about exact stacking order.

The compositor synchronizes output membership and preferred scale on
deferred scene updates, including before the first present. See the
[frame path](overview.md) and the [migration record](native-cutover.md).

## Damage and occlusion

`paint_entries_culled` in `src/backend/scene_paint.c` computes visibility
at paint time. Starting with buffer damage, it walks from the top of the
stack, subtracting covered rectangles until no damage remains. It draws
surviving items in the opposite order and skips blending where opacity
allows. Each monitor has a lazy `scene_output` pointer to its damage ring,
swapchain and scratch arrays. Lookup is constant time. Output destruction
or explicit abandonment clears the pointer before dropping listeners
and buffers. Layout removal prevents late damage from recreating the
state on a dying output. Scratch arrays grow geometrically.
A failed allocation leaves the old storage and capacity intact.

Buffer nodes can reuse a texture while the renderer and buffer remain
valid. Single-pixel buffers can draw as solid rectangles. The native
output keeps a list of frame waiters, so a frame callback pass visits
only its waiting surfaces.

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
