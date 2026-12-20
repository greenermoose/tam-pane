# Code taken from other projects

tam-pane is written fresh. When another project has code that works well,
we read it, then write it into tam-pane's own modules in C and in our own
style. This file lists every such piece: where it came from, what changed,
and why it earned its place. Ideas taken without code go in `ideas/`
instead.

When you take something new, add a row here in the same change.

**Reference clones.** These are kept outside this repository and are
updated with `tools/pull-references` (see `ideas/sources`):

- MangoWM: `~/Code/mango`, `https://github.com/mangowm/mango`, branch `main`.
  Read at commit `5ba74a95` (2026-11-17).
- Hyprland: `~/Code/hyprland`, `https://github.com/hyprwm/Hyprland`, branch
  `main`. A shallow clone, read at commit `f3e0768` (0.57.0 development,
  2026-11-17).

## Pieces taken

### Direct EGL/GLES2 renderer

- **tam-pane files:** `src/backend/egl_platform.c`,
  `src/backend/egl_renderer.c`, `src/backend/egl_texture.c`,
  `src/backend/egl_pass.c`, `src/backend/egl_format.c`,
  `src/backend/egl_internal.h`, `tests/test_egl_format.c`
- **Source:** wlroots 0.20 `render/egl.c`, `render/gles2/renderer.c`,
  `render/gles2/texture.c`, `render/gles2/pass.c`,
  `render/gles2/pixel_format.c`, `render/gles2/shaders/*`, and
  `util/matrix.c` (`~/Code/wlroots`, read at 0.21.0-dev), MIT (see
  COPYRIGHT).
- **How:** Rewritten into the modules above in tam-pane style with
  `tam_log` diagnostics. Kept: device-then-GBM-then-surfaceless
  platform order, per-buffer addon GL cache, renderbuffer-backed
  FBOs, immediate pass draws with save/restore of the previous EGL
  context, the four shader programs, and the pixel-format table
  contents. Changed: textures are cached per buffer with
  refcounting (wlroots allocates a wrapper per call); SHM render
  targets render to a GL texture and read back on submit; vertex
  batches are 32 quads on the heap instead of 86 on the stack;
  stride/alpha rules are restated for the table's packed formats
  instead of the generated format-info table; no libdrm link
  (device matching by `/proc/self/fd` path plus sysfs sibling nodes,
  0.7.52). Left out: render
  timers, syncobj timelines, color transforms, KHR_debug logging,
  context priority, and the `WLR_EGL_NO_MODIFIERS` toggle.
- **Why:** P6 0.7.51 retires wlroots' renderer behind the seam
  (opt-in; default flip 0.7.52, symbol retirement 0.7.54) while
  keeping the proven wlroots shapes. Details in `arch/renderer.md`.

### Swapchain, SHM allocator, and LUT color transform

- **tam-pane files:** `src/backend/swapchain.c`, `src/backend/shm_allocator.c`,
  `src/color_transform.c`, `tests/test_swapchain.c`,
  `tests/test_color_transform.c`
- **Source:** wlroots 0.20 `render/swapchain.c`,
  `types/output/swapchain.c` (configure/test/retry fence),
  `render/allocator/shm.c`, `render/color.c` LUT evaluation, and the
  private `render/drm_format_set.c` copy/intersect helpers
  (`~/Code/wlroots`, read at 0.21.0-dev), MIT (see COPYRIGHT).
- **How:** Slot lifecycle, lazy allocation, release signalling, and
  the configure test with implicit-modifier retry keep wlroots'
  semantics. Changed: chains embed by value with a rotating acquire
  cursor instead of a heap object plus scans from slot 0; no
  allocator-destroy listener (server teardown order owns it); format
  copy/intersect reimplemented locally; SHM buffers are own memfd
  mappings over packed formats only with overflow checks; color
  evaluation keeps wlroots' float rounding bit-exact (golden vectors
  captured from libwlroots before removal) but only the 3x1D LUT kind
  exists, in one allocation, with a shared-index bulk resample.
  Left out: LCMS2, matrix and pipeline transforms, DRM dumb and
  udmabuf allocators, and autocreate probing.
- **Why:** P6 0.7.54 retires the last wlroots renderer-stack symbol
  families while keeping proven buffer-lifecycle semantics.
  Details in `arch/renderer.md`.

### Rectangle and transform helpers

- **tam-pane files:** `include/tam-pane/geom.h`, `tests/test_geom.c`
- **Source:** wlroots 0.20 `util/box.c` and `util/transform.c`
  (`~/Code/wlroots`), MIT (see COPYRIGHT).
- **How:** Rewritten to tam-pane's `tp_rect`/`tp_frect` (`.w`/`.h`
  fields) as header-inline helpers with identical semantics: exclusive
  right/bottom edges, NULL counts as empty, closest point 1/256 inside
  the far edges (NaN on empty), and the eight output-transform cases.
  Only the operations tam-pane calls are kept (empty, intersection,
  closest point, rect/frect transform, transform invert/compose/coords,
  transformed size); unused wlroots helpers (bounds, contains-box,
  intersects, equal) were not carried over.
- **Why:** P6 0.7.50 retires the last `wlr_box_*` / `wlr_fbox_*` /
  `wlr_output_transform_*` symbols; the math is small, stable, and
  covered by `test_geom` against hand-computed cases for all eight
  transforms.

### Dwindle tree

- **tam-pane files:** `src/layout/dwindle.c`, `include/tam-pane/layout/dwindle.h`
- **Source:** MangoWM `src/layout/dwindle.c` (`dwindle_insert`,
  `dwindle_remove`, `dwindle_assign`, `dwindle_swap_clients`,
  `dwindle_move_next_to`, `get_block_path_and_ratios`,
  `count_block_items`, and `dwindle_manual_split` proportional insert and
  remove arithmetic), commit `5ba74a95`, GPL-3.0-or-later.
- **How:** Rewritten. It keeps the same binary tree: inner nodes split,
  leaves hold windows, and a removed leaf's sibling takes its parent's
  place. Added directional move (`tp_dwindle_move_dir`) and optional
  proportional split rebalancing (`proportional_split`) as pure functions
  without compositor state. Removed: the globals `server` and `config`,
  the static locked-node pointers, direct `Client` and `wlr_box` use, and
  resize calls inside the layout pass. Items are opaque pointers and
  placement goes through a callback, so the tree is tested without a
  display. The gap arithmetic is simplified.
- **Why:** The algorithm is small and correct, and it is exactly what
  dynamic tiling needs.

### Dwindle split rules

- **tam-pane files:** `src/layout/dwindle.c` (`tp_dwindle_auto_split`,
  `tp_dwindle_smart_split`, and re-choosing an unlocked split's
  orientation at layout time)
- **Source:** Hyprland
  `src/layout/algorithm/tiled/dwindle/DwindleAlgorithm.cpp`
  (`split_width_multiplier`, `smart_split`, `preserve_split`), commit
  `f3e0768`, BSD-3-Clause.
- **How:** Rewritten in C. The slope test `abs(dy/dx) < h/w` is multiplied
  out, so a zero delta never divides. Hyprland's ratio runs from 0.1 to
  1.9 around 1.0; ours is the first child's share, from 0.05 to 0.95.
- **Why:** These rules are why Hyprland's tiling feels right, and users
  coming from Hyprland expect them.

### Tag view model

- **tam-pane files:** `src/tags.c`, `include/tam-pane/tags.h`
- **Source:** MangoWM `include/mango/manage/monitor.h` (`tagset[2]`,
  `seltags`) and `include/mango/manage/client.h` (`VISIBLEON`), commit
  `5ba74a95`, GPL-3.0-or-later. The design is dwm's (MIT), carried through
  dwl.
- **How:** Rewritten as pure functions over a small `tp_tagview` struct.
  Showing an empty set, and toggling the last tag off, are both refused in
  one place. Mango's per-tag slot 0 for multi-tag views became
  `tp_tags_slot()`.
- **Why:** Tags are a core tam-pane feature, and this model has held up
  since dwm.

### wlroots protocol files

- **tam-pane files:** `protocols/wlr-layer-shell-unstable-v1.xml`,
  `protocols/wlr-foreign-toplevel-management-unstable-v1.xml`,
  `protocols/wlr-output-power-management-unstable-v1.xml`,
  `protocols/wlr-screencopy-unstable-v1.xml`,
  `protocols/wlr-output-management-unstable-v1.xml`,
  `protocols/wlr-gamma-control-unstable-v1.xml`,
  `protocols/input-method-unstable-v2.xml`,
  `protocols/wlr-data-control-unstable-v1.xml`
- **Source:** MangoWM `protocols/` commit `5ba74a95` (layer-shell,
  foreign-toplevel, output-power) and Hyprland `protocols/` commit
  `f3e0768` (screencopy, output-management, gamma-control, input-method-v2,
  wlr-data-control; upstream `wlr-protocols` MIT/permissive notices kept in
  each file).
- **How:** Copied unchanged.
- **Why:** Panels/bars/launchers (`layer-shell`, 0.0.5), window lists
  (`foreign-toplevel`, 0.2.0), DPMS output power (`output-power`, 0.2.0),
  screen capture (`screencopy`, 0.2.1), runtime output configuration
  (`output-management`, 0.2.1), gamma ramps (`gamma-control`, 0.2.1),
  input methods (`input-method-v2`, 0.2.2), and unfocused clipboard access
  (`wlr-data-control`, 0.2.2) need them.

### Native extension protocol inventory (0.8.1)

- **Source:** 19 unchanged XML files from wayland-protocols 1.49. The
  existing extension XMLs retain the sources above. wlroots 0.20.2
  (`d7835334`) provided the reference protocol inventory and version
  checks.
- **How:** XML notices are retained in `protocols/` and the generated
  C. The checked-in tables use libtam's `tools/gen-wire-protocol`.
  See [the protocol architecture](arch/protocols.md) for table ownership
  and version choices.

### Native server core (0.8.2)

- **Reference:** wlroots checkout `42c5c04d`,
  `types/wlr_security_context_v1.c`. Reviewed descriptor validation,
  commit and disconnect lifetimes, and sandbox metadata lookup.
- **Used:** The local protocol XML and libtam-wire core tables define the
  wire ABI. The server is implemented in tam-pane on libtam-wire and
  tam_loop. See [arch/wire-server.md](arch/wire-server.md).

### Native surfaces and buffers (0.8.3)

- **Reference:** wlroots checkout `42c5c04d`,
  `types/wlr_compositor.c`, `types/wlr_subcompositor.c`,
  `types/buffer/buffer.c`, `types/wlr_shm.c`,
  `types/wlr_linux_dmabuf_v1.c`, `types/wlr_viewporter.c`,
  `types/wlr_fractional_scale_v1.c`, and `types/wlr_presentation_time.c`.
- **Used:** Protocol and lifetime behavior checked against the pinned XML.
  tam-pane implements the state machine, resource ownership, and
  compositor-facing interface on libtam-wire. See
  [arch/wire-surfaces.md](arch/wire-surfaces.md).

### Nested backend wire tables and shapes

- **tam-pane files:** `src/backend/nested.c`,
  `src/backend/nested_wire.c`, `src/backend/nested_seat.c`
  (consuming libtam `src/tam_wire_xdg_protocol_gen.c`,
  `src/tam_wire_viewporter_protocol_gen.c`,
  `src/tam_wire_fractional_protocol_gen.c` and the pinned
  `protocols/xdg-shell.xml`, `protocols/viewporter.xml`,
  `protocols/fractional-scale-v1.xml` in libtam)
- **Source:** shape from wlroots 0.20/0.21-dev
  `backend/wayland/` (`~/Code/wlroots`, MIT; see COPYRIGHT)
  as already ported in 0.7.27–0.7.29; tables generated by
  libtam `tools/gen-wire-protocol` from the wayland-protocols
  XMLs (MIT, notices in each file).
- **How:** Rewritten onto libtam-wire client mode in 0.7.55:
  one queue with bounded sync/configure pumps replaces
  libwayland queues and the busy-loop queue; seat events
  during a pump go through a deferred deep-copy ring; host
  viewporter/fractional-scale negotiation moved from
  `src/monitor.c` into the backend. DMABUF, tablet, layers,
  and presentation feedback remain left out (SHM-only test
  backend). Details in `arch/nested.md`.
- **Why:** P6 0.7.55 unlinks `libwayland-client.so.0` from
  the compositor while keeping proven wlroots semantics.

### Native backend registry, output modes, buffer attributes

- **tam-pane files:** `src/backend/tp_backend.c`,
  `src/backend/tp_output.c`, `src/backend/tp_buffer.c`,
  `include/tam-pane/tp_backend.h`, `include/tam-pane/tp_output.h`,
  `include/tam-pane/buffer.h`, `tests/test_tp_backend.c`
- **Source:** wlroots 0.20 `backend/multi/backend.c` (grouped
  commit semantics), `include/wlr/types/wlr_output.h`
  (`wlr_output_preferred_mode` semantics, mode list),
  `include/wlr/types/wlr_buffer.h` (attribute lifetime contract),
  `include/wlr/types/wlr_input_device.h` (device types)
  (`~/Code/wlroots`, 0.20.0-rc4-221-g42c5c04d), MIT (see COPYRIGHT).
- **How:** Rewritten for P6 0.7.56: fixed registry replaces the
  multi-backend heap state, child scan, and per-commit
  malloc/qsort; mode snapshot replaces repeated mode-list walks;
  resolve-once replaces repeated virtual attribute getters. Kept:
  grouped test/commit order and failure behavior, preferred-mode
  and closest-refresh selection, buffer lock discipline. Left out:
  autocreate probing (explicit selection instead), native output
  state and damage (0.8.4/0.8.13). Details in `arch/backend.md`.
- **Why:** P6 0.7.56 retires `wlr_multi_backend` and
  `wlr_backend_autocreate` while keeping proven wlroots semantics
  on the paths compositing runs every frame.

### Lua 5.5.1 interpreter

- **tam-pane files:** `third_party/lua/*.[ch]`
- **Source:** Lua 5.5.1 release tarball
  (`https://www.lua.org/ftp/lua-5.5.1.tar.gz`), SHA-256
  `1c4b4068d67061f2a2231ad2b5422e77acea1487ea9890f6320af614f4373dce`,
  MIT License (notice kept in `third_party/lua/lua.h`).
- **How:** Copied from `lua-5.5.1/src/`, excluding the standalone CLI
  entry points (`lua.c`, `luac.c`, `onelua.c`). Every file is unchanged
  except `lstrlib.c`, which carries one tam-pane patch (below). Built
  statically with `-fvisibility=hidden`, `-DLUA_USE_POSIX` and
  `-DLUAI_PATTERNCHECK=tp_lua_pattern_check` (without `-DLUA_USE_DLOPEN` or
  `-rdynamic`), compiling only the core VM and safe standard libraries
  (omitting `linit.c`, `liolib.c`, `loslib.c`, `loadlib.c`, `ldblib.c`).
- **Patch (0.1.8, R1 finding 8):** Lua's pattern matcher (`string.find`,
  `match`, `gmatch`, `gsub`) runs in C, where the watchdog's count hook
  never fires, so a pathological pattern could run for hours. In
  `lstrlib.c`:
  - `MatchState` gains a `steps` counter, which `prepstate` zeroes;
  - `match()` calls `luai_patterncheck(L)` every 4096 steps;
  - `luai_patterncheck` expands to the embedder's `LUAI_PATTERNCHECK`
    when that is defined, and to nothing otherwise.

  tam-pane defines it as `tp_lua_pattern_check` (`src/lua.c`), which
  applies the watchdog's wall-clock deadline. Every patched line is
  marked `tam-pane patch`. To update Lua, copy the new release and
  re-apply these few lines. Retire the patch if Lua ever gains its own
  way to interrupt the matcher.
- **Why:** In-process Lua 5.5 scripting for configuration, bindings,
  hooks, rules, and layouts with no external library dependency and no
  symbol clash with `libinput`'s `liblua 5.4`.

### Lua watchdog pattern

- **tam-pane file:** `src/lua.c` (`watchdog_hook`, `guarded_pcall`)
- **Source:** Hyprland `src/config/lua/LuaCaller.cpp` (`guardedPCall`,
  `watchdogHook`), commit `f3e0768`, BSD-3-Clause.
- **How:** Rewritten in C17 for `struct tp_lua` with no globals, saving
  and restoring hook state across nested calls, and enforcing both an
  instruction budget and a `CLOCK_MONOTONIC` wall-clock deadline. tam-pane
  adds two things of its own:
  - since 0.1.8 the deadline also reaches into the pattern matcher,
    through the Lua patch above (`tp_lua_pattern_check`);
  - a counting allocator of tam-pane's own (`tp_lua_alloc`) caps a Lua
    state at 64 MiB inside guarded calls.
- **Why:** Prevents runaway Lua loops, runaway pattern matching and
  runaway allocation from stalling or killing the compositor.

## Compared with, not taken

- The overall shape of `src/server.c`, `src/monitor.c`, `src/client.c` and
  `src/input/` follows wlroots' own `tinywl` example (public domain), as
  every wlroots compositor does. It was checked against dwl and MangoWM's
  `src/main.c`, but none of their structure was copied.
- `src/text_input.c` was checked against MangoWM's
  `src/ext-protocol/text-input.c` for wlroots 0.20 `text-input-v3` and
  `input-method-v2` lifecycle details, and written fresh in `tam-pane`'s
  no-globals style with explicit session-lock (`s->locked`) isolation.

### Native output and seat (0.8.4)

- **Reference:** wlroots checkout `42c5c04d`, `types/output/output.c`,
  `types/wlr_xdg_output_v1.c`, `types/seat/wlr_seat{,_keyboard,_pointer}.c`,
  and `types/wlr_cursor_shape_v1.c`.
- **Use:** compared bind and completion ordering, capability teardown,
  focus and late-device initialization, wheel version handling, and
  cursor-shape validation with the pinned XML. The handlers use
  tam-pane resources and libtam-wire. See
  [arch/wire-output-seat.md](arch/wire-output-seat.md).

### Native window shell (0.8.5)

- **Reference:** wlroots checkout `42c5c04d`, `types/xdg_shell/`,
  `types/wlr_xdg_decoration_v1.c`, and `types/wlr_xdg_activation_v1.c`.
- **Use:** checked the configure lifecycle, popup geometry and grabs,
  decoration version behavior, and activation token lifecycle against
  the pinned XML. The native handlers use tam-pane resources and
  libtam-wire. See [arch/wire-window-shell.md](arch/wire-window-shell.md).

### Native layer shell (0.8.6)

- **Reference:** wlroots checkout `42c5c04d`,
  `types/wlr_layer_shell_v1.c`, `types/scene/layer_shell_v1.c`, and
  `types/xdg_shell/wlr_xdg_popup.c`.
- **Use:** Compared configure and role lifetimes, geometry, and popup
  parents with the pinned v4 XML. The native handlers use tam-pane
  resources and libtam-wire. See
  [arch/wire-layer-shell.md](arch/wire-layer-shell.md).

### Native clipboard and drag-and-drop (0.8.7)

The wlroots reference at `42c5c04d` informed offer ordering, drag action
negotiation, and teardown. We consulted `types/data_device/`,
`types/wlr_primary_selection_v1.c`, `types/wlr_data_control_v1.c`,
`types/wlr_ext_data_control_v1.c`, and `types/scene/drag_icon.c`.
tam-pane implements its own shared source and offer model on libtam-wire.
See [arch/wire-data-device.md](arch/wire-data-device.md).

### Native desktop shell (0.8.8)

The wlroots checkout at `42c5c04d` informed this port through
`types/wlr_foreign_toplevel_management_v1.c`,
`types/wlr_ext_foreign_toplevel_list_v1.c`, and
`types/wlr_ext_workspace_v1.c`. We compared parent and output event ordering,
manager stop behavior, and workspace transactions. The implementation uses
tam-pane's native xdg window state and libtam-wire resources. See
[arch/wire-desktop-shell.md](arch/wire-desktop-shell.md).

### Native session lock and idle (0.8.9)

wlroots at `42c5c04d` provided the reference in
`types/wlr_session_lock_v1.c`, `types/wlr_idle_notify_v1.c`,
`types/wlr_idle_inhibit_v1.c`, and
`types/wlr_keyboard_shortcuts_inhibit_v1.c`. The native implementation
uses tam-pane resource ownership, a presentation barrier, one display
timer, and surface-local shortcut lookup. See [the design](arch/wire-lock-idle.md).

### Native output control (0.8.10)

- **Reference:** wlroots checkout `42c5c04d`,
  `types/wlr_output_management_v1.c`,
  `types/wlr_output_power_management_v1.c`, and
  `types/wlr_gamma_control_v1.c`.
- **Used:** Cross-checked output snapshots and serials, protocol version
  gates, file layout, and control lifetimes against the pinned XML.
  The native implementations and client use libtam-wire. See
  [arch/wire-output-control.md](arch/wire-output-control.md).

## Native text input and input method (0.8.12)

The wlroots checkout at `42c5c04d`, especially
`types/wlr_text_input_v3.c` and `types/wlr_input_method_v2.c`, served as
a reference for resource lifetimes, popup roles, serials, and keyboard
grab initialization. The native relay uses tam-pane seat and surface
state. See [arch/wire-ime.md](arch/wire-ime.md).

## Native region algebra (0.8.13)

Consulted wlroots at `42c5c04d` for surface region snapshots,
damage-ring behavior, output-state ownership and renderer clipping.
See [arch/region.md](arch/region.md) for the reference files and the
native implementation design. The comparison measures the same
Pixman procedures used by the reference.

## Native compositor cutover groundwork (0.8.14)

Consulted wlroots at `42c5c04d`. The SHM upload contract follows the
release ordering in `types/wlr_compositor.c` and
`types/buffer/client.c`. The source rectangle follows the compositor’s
full-buffer default and inverse viewport transform. The nested dispatch
uses `backend/wayland/backend.c` as a reference for dispatch and flushing.
The surrounding design also uses
`types/scene/surface.c`, `types/seat/wlr_seat_keyboard.c`, and
`backend/drm/drm.c` as references for frame pacing, focus and key
delivery, and DRM flip completion. See
[arch/native-cutover.md](arch/native-cutover.md).

## Native platform layer and wlroots unlink (0.8.29)

- **Reference:** wlroots 0.20.2 at `d7835334` and the checkout at
  `42c5c04d`: `types/output/output.c`, `types/output/state.c`,
  `types/output/swapchain.c`, `types/buffer/buffer.c`,
  `types/wlr_keyboard.c`, `types/wlr_keyboard_group.c`,
  `types/wlr_pointer.c`, `render/drm_format_set.c`, `util/addon.c`,
  and libwayland's `wl_signal_emit_mutable` (MIT; see COPYRIGHT).
- **Used:** Field names, the pending-state commit mask, the buffer
  lock and drop contract, the cursor-marker emission and grouped
  output commits. tam-pane writes its own implementations on tam_loop
  and libtam-keymap. It differs in applying output state only after
  the backend succeeds, publishing modifiers once per change, counting
  key holders per group, and reporting unplugged keys separately from
  releases. See [arch/platform.md](arch/platform.md).
- **Opaque region clipping** follows `types/wlr_compositor.c`, which
  intersects the client hint with the surface. **Direct scanout
  failure** follows the buffer lock release in `types/output/state.c`.

## Virtual keyboard protocol

The Wayland XML comes from [IBus 1.5.35](https://github.com/ibus/ibus/blob/1.5.35/client/wayland/virtual-keyboard-unstable-v1.xml)
on 2026-12-19. Its MIT notice is preserved in the file.
The server tables were generated with libtam’s gen-wire-protocol.
