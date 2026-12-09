# B20: Mouse cursor does not move or update on idle outputs

- **Status:** Fix available
- **Severity:** high
- **Affected versions:** 0.7.44, 0.7.45
- **Fixed in:** 0.7.46
- **Reported:** 2026-12-09, by Fred ("Mouse cursor is not working")
- **Found by:** Fred, on bosgame after updating to 0.7.45

## What happens

Moving the mouse on an idle output fails to move or paint the software
cursor (or leaves trails/ghosts when visuals are enabled). In addition,
reloading `cursor_theme`/`cursor_size` is ignored, hotspots on scaled
outputs are shifted, and every pointer motion re-imports the cursor
buffer texture.

## What should happen

Moving the pointer immediately schedules a frame with the old and new
cursor rectangles damaged, repaints cleanly without trails, applies
hotspots at the buffer's pixel scale, and only re-uploads the output
cursor texture when the image or active output changes.

## Steps to reproduce

Run `tam-pane` 0.7.44 or 0.7.45 on a DRM session (where `tp_kms_output_impl`
uses software cursors) and move the mouse over an idle desktop.

## Cause

1. When `0.7.44` retired `wlr_scene_output`, `src/backend/scene.c` only
   attached `output->events.destroy` and omitted `output->events.damage`,
   `output->events.needs_frame`, and `output->events.commit`. In wlroots,
   software `wlr_output_cursor` moves emit `output->events.damage` and do
   not call `wlr_output_schedule_frame()` themselves, so cursor damage was
   dropped and no frame was scheduled (or the software cursor pass clipped
   to an empty `buffer_damage` region).
2. `src/backend/cursor.c:present_on_outputs()` called
   `wlr_output_cursor_set_buffer()` on every motion event (re-importing a
   new GL texture each time), divided logical hotspots by `buffer_scale` a
   second time instead of multiplying to buffer pixels, ignored
   `surface->current.dx/dy`, and truncated layout coordinates toward zero
   instead of `floor()`.
3. `0.7.45` regressions: `tp_pointer_apply_settings()` did not invalidate
   the live named-cursor short-circuit on theme/size reload, and
   `tp_xcursor_cache_clear()` was not called on GPU reset or shutdown.

## Fix and verification

Fixed in `0.7.46`:
- `src/backend/scene.c`: listen to `output->events.damage` (transforming
  each rect into buffer coordinates and scheduling a frame),
  `output->events.needs_frame`, and `output->events.commit`.
- `src/backend/cursor.c`: track per-output applied image state so motion
  only calls `output_cursor_move()`, fix hotspot buffer-pixel scaling,
  apply `surface->current.dx/dy`, and use `floor()`.
- `src/input/pointer.c` & `src/server.c`: invalidate named cursor on
  settings reload and clear the Xcursor cache on GPU reset and shutdown.
- `src/visuals.c`: clip software cursor pass to `buffer_damage`.
- Regression tests added in `tests/test_cursor.c`.
