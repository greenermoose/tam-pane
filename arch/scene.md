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
