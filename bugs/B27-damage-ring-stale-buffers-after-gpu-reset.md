# B27: Damage ring reuses stale buffer state; no repaint after GPU reset

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.7.19–0.7.46
- **Fixed in:** 0.7.47
- **Reported:** 2026-12-09, by Claude Code (Opus 5.5)
- **Found by:** R3

## What happens

After a GPU reset (or any swapchain rebuild at the same size), an output
can keep showing the old frame until something damages it. When it does
repaint, only the damaged part is drawn into a new buffer whose other
pixels are undefined, so garbage can show around it.

## What should happen

A buffer the ring has not seen before is painted whole, and recovery
repaints every output.

## Steps to reproduce

Trigger a GPU reset (renderer `lost`), or have the swapchain fall back to
another format or modifier at the same size. Then move only the cursor.

## Cause

`src/backend/scene_damage.c` matched slots by raw `wlr_buffer *` value and
never forgot a destroyed buffer. A new swapchain buffer allocated at a
freed buffer's address inherited that slot's age damage instead of
whole-buffer damage. wlroots' `wlr_damage_ring` listens to
`buffer->events.destroy` for this reason. Separately,
`on_renderer_lost_idle` only scheduled a frame. With an empty damage ring,
`tp_scene_commit_output` returns before painting.

## Fix and verification

0.7.47 gives each slot a destroy listener that frees it, and recovery
now calls `tp_scene_damage_output()`. Regression test:
`test_destroyed_buffer_forgotten` in `tests/test_scene_damage.c`.
