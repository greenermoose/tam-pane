# Data structures (0.2.5)

This file describes the structures as they are built today. Update it in
the same commit as any change to them.

## tp_server (`include/tam-pane/server.h`)

- **What it is:** the one object that holds all compositor state. It is
  created on `main`'s stack and passed to every module. There are no
  globals.
- **It holds:**
  - the wlroots core: display, event loop, renderer, allocator
    and compositor, plus the native backend registry (`backends`,
    `struct tp_backend_registry`, 0.7.56; see `arch/backend.md`)
    in place of a single `wlr_backend *`;
  - the scene, with eight layer trees (`enum tp_layer`) from background
    to `TP_LAYER_LOCK` (above `TP_LAYER_OVERLAY`, 0.2.0). Present paints
    that tree. `TAM_PANE_NODES` default `tam` (0.7.34; since 0.7.31)
    builds freeze, lock background, overlay chrome, and live client
    trees on `tp_scene_node` lists beside the wlroots children.
    Explicit `wlr` keeps `wlr_scene` until retirement. From `0.7.41`,
    secondary-output presentations copy the surface leaf. The surface-leaf
    rule is `arch/scene.md`;
  - the output layout;
  - lists of monitors, clients, the focus stack and keyboards,
    `focused_client` (`struct tp_client *`, explicit focused window kept
    separately from the seat's keyboard surface so popup grabs do not
    lose window focus, 0.1.19), and `selmon`, the monitor that receives
    new windows;
  - the listeners, grouped by the module that owns them;
  - `grab` (`struct tp_pointer_grab`), explicit state for an active
    `Meta+Left/Right` pointer move or resize drag (no globals). A tiled
    drag (`struct tp_layout_drag`, 0.2.5) wraps engine-specific drag state
    (dwindle split nodes, master-stack `mfact`, or scroller column width)
    with a generation counter. When `tp_layout_drag_valid` fails, the drag
    begins again from the pointer, so it never touches freed state (0.1.5).
  - `layer_shell` (`struct wlr_layer_shell_v1`) and `focused_layer`
    (`struct tp_layer_surface *`) for exclusive or on-demand layer keyboard
    focus.
  - `security_context_mgr` (`struct wlr_security_context_manager_v1`),
    `locker_client` (`struct wl_client *`,
    cleared on disconnect via `locker_client_destroy`, 0.2.0), and
    `capture_clients` (`struct wl_list` of authorized raw-capture
    connections, each automatically removed on disconnect, 0.2.1) for the
    global filter and per-role policies (`src/security.c`,
    `arch/protocols.md`). Privileged globals and exclusive OVERLAY keyboard
    focus are denied to sandboxed clients and cross-UID connections,
    `ext_session_lock_manager_v1` is granted
    exclusively to `locker_client`, and raw capture globals are granted
    only to `capture_clients`.
  - P3 shell protocol managers (0.2.0): `foreign_toplevel_mgr` and
    `ext_foreign_toplevel_list` (`src/foreign_toplevel.c`),
    `workspace_mgr` (`src/workspace.c`), `session_lock_mgr` +
    `active_lock` + `lock_surfaces` + `lock_bg_tree` + `locked`
    (`src/session_lock.c`), `idle_notifier` + `idle_inhibit_mgr` +
    `idle_inhibitors` (`src/idle.c`), and `output_power_mgr`
    (`src/output_power.c`).
  - P3 screens and capture managers (0.2.1): `screencopy_mgr`,
    `image_copy_capture_mgr`, `output_capture_source_mgr`, and
    `toplevel_capture_source_mgr` (`src/capture.c`); `xdg_output_mgr`,
    `output_mgr` (with `output_mgmt_applying` guard), and `gamma_mgr`
    wired to `wlr_scene` (`src/output_mgmt.c`); and `cursor_shape_mgr`
    with `cursor_shape_name` (`src/input/pointer.c`).
  - P3 text, activation, clipboard, and decoration managers (0.2.2):
    `text_input_mgr`, `input_method_mgr`, and `im_relay` (`src/text_input.c`,
    deactivated and keyboard grabs bypassed while `s->locked`);
    `xdg_activation` (`src/xdg_activation.c`, ignored while `s->locked`);
    `primary_selection_mgr` (wired to `request_set_primary_selection` in
    `src/input/input.c`), `data_control_mgr`, and `ext_data_control_mgr`;
    and `xdg_decoration_mgr` (`src/decoration.c`, server-side enforced on
    tiled windows, tracked per client in `tp_client.decoration`).
  - P3 IPC server (0.2.3): `ipc` (`struct tp_ipc_server *`, `src/ipc.c`,
    wire helpers and `tam-pane msg` client in `src/ipc_proto.c`, spec in
    `arch/ipc.md`). Owns the non-blocking Unix socket at
    `$XDG_RUNTIME_DIR/tam-pane/<socket>.sock` (`TAM_PANE_SOCKET`),
    per-client read/write buffers (capped at `TP_IPC_MAX_OUTBUF` with
    slow-subscriber eviction), `SO_PEERCRED` same-UID check, and
    per-event-kind subscriber counts. `SIGHUP` shuts down cleanly like
    `SIGTERM`/`SIGINT` (R1 finding 17); reloads use `tam-pane msg reload`
    or `tp.dsp.reload()`.
  - `arrange_idle` (`struct wl_event_source *`, `src/layout/arrange.c`,
    0.2.4): single server-owned Wayland idle source armed by `tp_arrange()`
    and `tp_arrange_all()`, coalescing multiple layout mutations into one
    arrange pass per dirty monitor per idle (`tp_arrange_flush()`), with a
    single post-batch `tp_idle_update_inhibit()` and
    `tp_pointer_refocus_now()` call and teardown cleanup in
    `tp_arrange_finish()`.
- **Compositor keys:** `change_vt` switches VT for Ctrl+Alt+F-keys. It is
  set only when `session` exists (DRM), and tests may substitute their
  own. `quit_requested` is set by `tp_server_quit`, which the emergency
  quit (Ctrl+Alt+Shift+Backspace) also calls (0.1.9).
- **Listener ownership:** each module removes its own listeners in its
  `*_finish` function, before `tp_server_finish` destroys anything.
- **Settings:** `settings` (`struct tp_settings`) holds every user setting
  in one small value struct (`gap_inner`, `gap_outer`, `split_ratio`,
  `width_bias`, `preserve_split`, `smart_split`, `proportional_split`,
  `resize_step`, fixed-buffer `terminal` and `cursor_theme`, `cursor_size`,
  `repeat_rate`, `repeat_delay`). Populated from compiled-in defaults and
  overlaid atomically from `~/.config/tam-pane/init.lua` via `lua`.
- **Lua runtime:** `lua` (`struct tp_lua *`, `include/tam-pane/lua.h`,
  `src/lua.c`, `src/lua_bindings.c`, `src/lua_events.c`, `src/lua_rules.c`)
  owns the embedded Lua 5.5 `lua_State`, watchdog state (instruction budget
  and monotonic deadline, also checked by the patched pattern matcher),
  the memory count of its counting allocator (`mem_used`, capped at
  `TP_LUA_MEMORY_MAX` inside guarded calls), the spawn handlers
  (`spawn_fn` for `tp.spawn(cmd)`, `spawn_argv_fn` for
  `tp.spawn{...}`), staged and active key-binding tables
  (`active_binds` / `staged_binds`, seeded from Lua defaults on creation),
  staged and active event hook lists (`active_hooks` / `staged_hooks`),
  staged and active window-rule lists (`active_rules` / `staged_rules`,
  matching via a cached `string.find` registry reference and committing
  atomically with settings, bindings, and hooks), and the compositor action
  callback (`tp_action_run`). Stored in `LUA_REGISTRYINDEX` by
  lightuserdata key; no globals and no wlroots dependency.
- **Deferred event queue:** `events` (`struct tp_event_queue`,
  `include/tam-pane/server_events.h`, `src/events.c`) holds a heap-backed
  ring buffer, capped at 256 entries, of `struct tp_queued_event`: a plain
  value snapshot (`struct tp_event`) plus its cascade `depth`. Events are
  enqueued whenever Lua hooks or IPC subscribers exist for that event kind,
  and drained to both (`src/events.c`, 0.2.3).
  - Events the compositor raises (depth 0) are drained by a one-shot
    `idle` source after the wlroots callbacks return.
  - Events raised while hooks run (`draining`) are one round deeper. They
    are drained by the `timer` source, so epoll runs between batches, and
    past `TP_EVENT_CASCADE_MAX` (16) rounds they are dropped with a
    warning (0.1.6).
  - The `startup` event is emitted once by `tp_server_start` (0.1.7).

## tp_monitor (`include/tam-pane/monitor.h`)

- **`area`:** the whole output, in layout coordinates.
- **`usable`:** `area` minus panels' exclusive zones (`tp_layers_arrange`).
- **`layers`:** `tp_layer_surface` list bound to this monitor.
- **`focus`:** remembered window per single tag, plus shared slot 0 for
  combined views. Focus changes update only the active slot; invalid
  candidates fall back to the most recently focused visible window.
- **`view`:** the monitor's tag view (below).
- **`layouts`:** `TP_TAG_SLOTS` `struct tp_layout` slots (`include/tam-pane/layout/layout.h`,
  0.2.5), one per single tag plus slot 0 for multi-tag views. Each slot
  holds its active `enum tp_layout_kind` (`dwindle`, `master`, `scroller`,
  or `monocle`) plus the per-engine state so switching tags or layouts
  preserves split ratios, `mfact`/`nmaster`, and scroller column widths.
  `tp_monitor_layout()` returns the slot for the current view.
- **`workspaces`:** opaque `struct tp_monitor_workspaces *`
  (`src/workspace.c`, 0.2.0) holding this monitor's
  `ext_workspace_group_handle_v1` and 9 `ext_workspace_handle_v1` entries.
- **`arrange_dirty` / `arrange_count`:** per-monitor dirty flag and
  monotonic completed-arrange counter (`src/layout/arrange.c`, 0.2.4) used
  to coalesce repeated `tp_arrange()` calls onto one pass per idle.

## tp_parked_monitor (`include/tam-pane/monitor.h`, 0.2.13)

- What a removed monitor showed, kept in `tp_server.parked_monitors`
  (newest first, at most `TP_PARKED_MONITORS_MAX`, 8) under its output
  name, so an output dropped and re-added by a suspend comes back as it
  was (B10).
- **Fields:** `name`, `view` (both tag-view slots, so Meta+Tab still
  goes to the former tag) and the `layouts` slots, moved out of the
  monitor whole.
- **Lifetime:** `on_destroy` in `src/monitor.c` parks the monitor before
  its windows move to the heir; `on_new_output` gives an entry with the
  same name back and frees it, then drops from the restored layouts
  every window that is no longer on that monitor.
- **No freed windows:** the kept layouts still hold the windows that were
  tiled there. `tp_monitors_forget_parked` drops a window from every
  entry when it unmaps (`tp_client_apply_unmap`) and when its home is
  cleared by an explicit move (`tp_client_clear_home`).

## tp_layer_surface (`include/tam-pane/layer.h`)

- One `wlr_layer_surface_v1` (panel, bar, launcher, or notification) bound to
  a `tp_monitor`.
- **Fields:** `mon`, `layer_surface`, `scene` (`wlr_scene_layer_surface_v1`,
  with `node.data` left `NULL` so `tp_client_at` never confuses it with a
  toplevel), `popup_tree` (in `TP_LAYER_OVERLAY`, synced to the surface's
  layout position), `mapped`, current `layer`, and its five listeners.
- **Arrangement:** `tp_layers_arrange()` runs two passes (exclusive surfaces
  first, then non-exclusive) from `OVERLAY` down to `BACKGROUND` to shrink
  `tp_monitor.usable`.

## tp_client (`include/tam-pane/client.h`)

- One managed xdg toplevel (`wlr_xdg_toplevel`). Accessors
  (`tp_client_surface`, `tp_client_app_id`, `tp_client_title`,
  `tp_client_set_activated`) and shared `tp_client_apply_map` /
  `tp_client_apply_unmap` pipelines keep map/unmap logic in one place.
  Opt-in XWayland (`TP_CLIENT_XWAYLAND`, 0.2.6) was retired in 0.7.42.
- **Fields:** its monitor; `home_output` (remembered output name when
  displaced by hot-plug disconnect, cleared when reclaimed or explicitly moved
  to another monitor); `home_float_geom` (its floating place when it left
  `home_output`, relative to that output's origin, given back on return,
  0.2.13); its tag mask; whether it is mapped, floating,
  fullscreen, or in the scratchpad (`scratchpad`, `scratchpad_visible`,
  0.2.5); its current and floating geometry; its scene tree; and its
  listeners.
- **Kept small on purpose.** Effects, animations and Lua state will live
  in their own modules, keyed by the client, not as more fields.
- **Two lists:**
  - `link`, in `tp_server.clients`, newest first. Layout order uses this
    list.
  - `flink`, in `tp_server.focus_stack`, most recently focused first.
- **Fullscreen across map (0.1.12):** `on_map` honours a fullscreen
  request made before the window mapped, and `on_unmap` clears the flag,
  so a remapped window follows the client's current request and is never
  left marked fullscreen in the tile or float layer.
- **Popups (0.1.13):** an xdg popup rides on its parent's content tree.
  On its first commit it is unconstrained against its window's monitor
  (`usable`, or `area` when the window is fullscreen), in the root
  toplevel's surface coordinates, so menus near an edge flip or slide
  onto the screen. It is unconstrained again on each
  `xdg_popup.reposition`, which GTK 4 uses to move a popover (0.1.15,
  B7). Layer-surface popups do the same in `src/layer.c`, parented on
  the overlay. Under default `TAM_PANE_NODES=tam` (0.7.34) live clients use the
  surface leaf; explicit `wlr` keeps those `wlr_scene` trees until
  retirement. The rule, one surface leaf per window and a shell-parented
  popup above it, is `arch/scene.md`.
- **Floating place (0.1.17):** every window keeps `float_geom`, the
  place Meta+V floats it to. A window that opens tiled gets half its
  monitor, centred; a window that opens floating keeps its own size if
  it is at least 64x64. Every place is centred unless a rule gives
  coordinates. `tp_client_carry_float` moves the place with the window,
  tiled or not, and a place off the window's monitor counts as a first
  float (B9).
- **Monitor membership (0.1.10):** every change of `mon` goes through
  `tp_client_attach` (`src/client.c`). It first calls `tp_client_detach`,
  which drops the window from its monitor's `focus` slots and layout
  trees, so a monitor never keeps a window that left. The callers are
  `on_map`, `tp_client_set_monitor`, a floating drag in `update_grab`,
  and hot-plug in `src/monitor.c`. `tp_client_carry_float` moves the
  floating place between usable areas, and `tp_client_clear_home`
  forgets `home_output` and drops the window from kept layouts
  (`tp_parked_monitor`). `on_unmap` detaches without changing `mon`.

## Tags (`include/tam-pane/tags.h`)

- **`tp_tags_t`:** a 32-bit mask; tags 1 to 9 are bits 0 to 8.
- **`tp_tagview`:** two slots (current and previous) and the index of the
  current one.
  - `show` swaps to the other slot and sets it.
  - `back` swaps.
  - `toggle` edits the current slot.
- **Refusals in one place:** an empty view, or showing the view already
  shown, is refused.
- **Visibility:** a window is visible when `tags & current` is not zero.
- **Tree choice:** `tp_tags_slot(view)` is the tag number for a single-tag
  view, and 0 otherwise.

## The dwindle tree (`include/tam-pane/layout/dwindle.h`)

- **Nodes:** leaves hold an opaque `item` (a `tp_client` in the
  compositor; a small integer in tests). Inner nodes hold:
  - `ratio`, the first child's share, from 0.05 to 0.95;
  - `split_h`, true when the children are side by side;
  - `locked`, true when the orientation is never re-chosen;
  - `box`, the area assigned at the last layout.
- **Generation:** `gen` changes whenever the tree frees a node (remove,
  clear), so holders of node pointers can tell when they may be stale
  (0.1.5).
- **Insert `x` next to `y`:** `y`'s leaf is replaced by a new inner node,
  with children `x` and `y` (or `y` and `x`). When `y` is unknown, the
  last leaf is used.
- **Remove `x`:** `x`'s sibling, with its whole subtree and ratios, takes
  the parent's place.
- **Layout:**
  - A depth-first pass. An unlocked node re-chooses its orientation as
    `w > h * width_bias`.
  - The span minus the gap is split by `ratio`, and both parts are at
    least one pixel.
  - Each leaf is reported through the `place` callback.
- **Choosing a split:**
  - `tp_dwindle_auto_split` (longer side; the pointer's half decides
    which side comes first);
  - `tp_dwindle_smart_split` (the pointer's direction from the centre
    picks the edge, and the orientation is locked).
- **Resizing and moving:**
  - `tp_dwindle_resize` adjusts the nearest split ancestor in a direction
    (falling back to the nearest ancestor on that axis at screen edges);
  - `tp_dwindle_drag_begin` / `tp_dwindle_drag_update` capture and update
    the nearest horizontal and vertical splits during a pointer resize;
  - `tp_dwindle_neighbor`, `tp_dwindle_swap_dir`, and `tp_dwindle_move_dir`
    find adjacent leaves geometrically, swap them, or re-insert a window
    next to its neighbor;
  - `proportional_split` (optional, off by default) scales same-direction
    sibling runs proportionally on insert and restores shares on remove.
- **Cost:** insert and remove are O(n) in the number of windows, because
  of the find. Layout is O(n). With tens of windows this is nothing; a
  pointer from client to leaf would make find O(1) if it is ever needed.

## Arrange (`src/layout/arrange.c`)

For one monitor, arrange:

1. Shows or hides every window by tag. Fullscreen and floating windows
   are placed directly.
2. Syncs the current tree: it drops leaves that are no longer visible and
   tiled on this monitor, and inserts newcomers, oldest first, next to the
   most recently focused window that is already in the tree. A window
   being mapped is already at the top of the focus stack, so the plain
   focus top would be the newcomer itself (fixed in 0.1.11, R1 finding
   12).
3. Lays the tree out over `usable` minus the outer gap.
4. Refreshes pointer focus, because windows may have moved under a still
   cursor.

## Swapchain, SHM allocator, and color transform (0.7.54)

- **`tp_swapchain`** (`include/tam-pane/swapchain.h`,
  `src/backend/swapchain.c`): embedded by value in each monitor's
  scene output state. Four slots with release listeners, a rotating
  acquire cursor, the configured `wlr_drm_format`, and the allocator
  pointer. No heap object and no allocator-destroy listener; the
  server teardown order finishes chains first.
- **`tp_shm_allocator` / `tp_shm_buffer`** (`src/backend/shm_allocator.c`):
  memfd-backed `MAP_SHARED` buffers behind `wlr_allocator`; the
  data-pointer mapping and the `get_shm` fd are the same storage.
  Packed formats only, overflow-checked stride and size.
- **`tp_color_transform`** (`include/tam-pane/color_transform.h`,
  `src/color_transform.c`): one allocation holding the header and
  three `dim`-entry ramps, refcounted. Night light stores one 256-entry
  transform in `tp_server.gamma_transform`; per-output native-size
  transforms are built on commit. The KMS backend consumes one
  pending transform per output through `tp_backend_set_pending_gamma`
  (active flag plus owned reference; NULL pending means clear).

## Direct EGL renderer (0.7.51, `arch/renderer.md`)

- **What it is:** direct Mesa EGL/GLES2 renderer behind the
  `wlr_renderer` seam. Opt-in in 0.7.51, default in 0.7.52, sole
  path since 0.7.54 (`TAM_PANE_RENDERER=tam` rejected). The decisions, omissions, and cache rules are in
  `arch/renderer.md`; this section only names the structures.
- **`tp_egl`:** EGL display/context/device, loaded entry points,
  DMA-BUF texture/render format sets. Created by device platform,
  then GBM, then surfaceless (no DRM fd). The display is never
  terminated on destroy; the context is.
- **`tp_egl_buffer`:** one per live `wlr_buffer` on the renderer,
  in a `wl_list`, released by a `wlr_addon` on the buffer. DMABUF
  buffers hold `image`/`rbo`/`fbo`/`tex`; data-pointer buffers
  hold the render-target `tex`/`fbo` pair (painted, then read
  back on submit) plus their format and stride.
- **`tp_egl_texture`:** refcounted wrapper, one cached per buffer.
  DMABUF wrappers borrow the buffer's GL texture and hold one
  buffer lock per reference; data-pointer wrappers own their GL
  texture. `cached_texture` on the buffer names the wrapper; a
  dead buffer nulls the wrapper's `buffer` pointer instead of
  freeing a still-referenced texture.
- **Damage ring note (0.7.51):** `tp_damage_ring_rotate` skips the
  slot unions when current damage is empty; results unchanged.

## Nested backend wire client (0.7.55)

Decisions in `arch/nested.md`. The backend is an SHM-only
libtam-wire client; `src/backend/nested_internal.h` holds:

- **`tp_nested_backend`**: the `tam_wire` connection, bound
  global ids (registry, compositor, xdg_wm_base, shm,
  viewporter, fractional-scale manager), output/seat/buffer
  lists, the SHM `wlr_drm_format_set` (kept only because
  `wlr_output_impl.get_*_formats` returns that type until
  0.7.56), pump state (`pumping`, sync callback id), and the
  deferred-event ring.
- **`tp_nested_deferred` ring** (128 slots): seat-family
  closures copied while a sync/configure pump runs — strings
  and arrays deep-copied, fds taken — replayed in order when
  the pump ends. `tp_nested_output.pending_host_scale` uses
  the same defer-until-tail pattern for host scale callbacks.
- **Wire ids, not proxies**: outputs carry
  surface/xdg_surface/xdg_toplevel/frame-callback/viewport/
  fractional-scale ids; seats carry seat/pointer/keyboard ids;
  buffers carry their `wl_buffer` id. Each id's tam_wire
  `data` points at the owning struct, so dispatch is one
  interface/opcode switch and surface-to-output lookup is the
  map's O(1) `tam_wire_object_get`.
- **`tp_monitor` host fields** shrink to values only
  (`host_scale`, `host_w`, `host_h`); the wire objects moved
  into the nested backend in 0.7.55.

## Native backend registry, output and buffer views (0.7.56)

Decisions in `arch/backend.md`. The structures:

- **`tp_backend_registry` / `tp_backend`**
  (`include/tam-pane/tp_backend.h`, `src/backend/tp_backend.c`):
  fixed array of at most 4 entries embedded in `tp_server`. Each
  entry owns one `wlr_backend *`, its kind, cached `drm_fd` and
  `buffer_caps`, a started flag, two forwarder listeners, and direct
  new-output/new-input callbacks. The registry must not be copied
  after the first add. Grouped test/commit collects per-backend
  states in registry order into a 16-entry stack array (zero heap);
  oversized or unregistered batches fall back to one-by-one calls.
- **`tp_output` / `tp_mode`** (`include/tam-pane/tp_output.h`,
  `src/backend/tp_output.c`): stack snapshot of one `wlr_output`:
  copied name, up to 32 modes by value with their `wlr_output_mode`
  pointers, and the preferred index. Preferred lookup is O(1) with
  wlroots semantics; mode match keeps monitor semantics.
- **`tp_buffer`** (`include/tam-pane/buffer.h`,
  `src/backend/tp_buffer.c`): stack view of one `wlr_buffer` with
  DMABUF and SHM attributes resolved once by value, plus caps and
  lock/unlock/drop forwarding wrappers. No heap object.
- **`tp_input_device`** (`include/tam-pane/input.h`): server-side
  device record gains native `kind` and `name[128]` snapshots at
  track time; the `wlr_input_device *` payload remains until the
  0.8.4 seat cutover. Kind translation lives in
  `src/backend/tp_backend.c`.
