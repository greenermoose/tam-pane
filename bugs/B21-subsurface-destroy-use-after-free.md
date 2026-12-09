# B21: Subsurface destroy UAF, scene reparent damage, and popup node leaks

- **Status:** Fix available
- **Severity:** critical
- **Affected versions:** 0.7.31–0.7.45
- **Fixed in:** 0.7.46
- **Reported:** 2026-12-09, by code review
- **Found by:** 0.7.46 codebase audit

## What happens

1. When a subsurface is destroyed before its parent surface commits,
   `on_surface_watch_destroy()` removes the watch without destroying the
   corresponding interior `TP_SNODE_BUFFER` node, leaving a dangling
   `wlr_surface *` dereferenced by render and hit-test passes.
2. Every XDG popup and layer-shell popup leaks two `tp_scene_node`s
   (`tree` + `surface`) on destroy because neither `tp_popup` nor
   `tp_layer_popup` destroys its `tp_tree`.
3. `tp_scene_node_reparent()` damages old bounds after changing `parent`
   (damaging at the new parent's origin) and does not propagate `server`
   to descendants; `own_buffer(node, NULL)` leaves stale `w`/`h`;
   `tp_scene_buffer_set_transform()` and clearing `source_box` miss
   damage; `tp_scene_node_destroy()` does not clear `parent->main`.

## What should happen

Subsurface destruction immediately purges any interior buffer referencing
the dead surface, popup destruction destroys its scene tree, and scene
reparent/buffer mutations damage the exact old and new regions.

## Steps to reproduce

Open and close popups/menus in XDG or layer-shell clients (node leak), or
destroy a subsurface while its parent remains mapped without committing
(ASan UAF on next hit-test or frame).

## Cause

Missing cleanup in `src/backend/scene_node.c`, `src/client.c`, and
`src/layer.c`.

## Fix and verification

Fixed in `0.7.46` across `src/backend/scene_node.c`, `src/client.c`, and
`src/layer.c`. Verified with `make test`.
