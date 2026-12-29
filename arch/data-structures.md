# State and ownership

The [overview](overview.md) shows how these objects interact. Headers under
`include/tam-pane/` define the interfaces between subsystems. Each module
keeps its private representation beside its implementation.

## Server

`tp_server` coordinates one session. It holds the libtam event loop,
backend registry, output layout, native scene, settings, Lua runtime,
event queue and IPC server. Initialization sets up lists and scene slots
before a backend can report a device. Each listener must be detached
before its owner disappears. A deferred job also needs cancellation
before its data is freed.

The server keeps nine ordered layers. Background and bottom come first,
then tile, float, top, fullscreen, freeze, overlay and lock. Each layer
has two anchor lists and an enable flag. The painter walks bottom to top
for drawing. Hit testing starts at the top and respects input regions.

## Windows, surfaces and focus

- A `tp_client` is a managed window or [launch frame](launch.md).
  Its `link` and `flink` participate in separate client and focus lists.
  Raising a scene node changes stacking without rewriting focus history.
- The client owns the window tree, border nodes, temporary fill and content
  placement. Chrome can show before a size acknowledgement. The
  `await_configure` serial and `content_shown` flag govern that transition.
  `client.c` manages mapping and scene lifetime. `client_actions.c` handles
  tag changes, moves, floating, fullscreen, scratchpad and monitor changes.
- A `surface_tree` links a wire surface to outer, content and buffer nodes.
  Its borrowed window, keyboard owner and capture target can disappear
  independently. Role teardown clears role-specific state even if the
  surface remains alive. A detached child can stay parked until reattached.
- `tp_native_scene` tracks the effective seat targets, drag state, lock
  and IME overlays and output records. A `native_output` pairs a monitor
  with a wire output and keeps frame waiters and presentation samples.
  Membership synchronization tests surfaces against outputs and secondary
  copies. The basic pass costs one intersection per visible surface and
  output, plus ancestor and copy lookups.

## Monitors and views

A `tp_monitor` keeps its hardware output, layout rectangle, usable area,
layers, tag views, remembered focus and layout slots. Exclusive panels
reduce the usable rectangle. Logical disablement and power state are
separate. In mirror mode `tp_monitor_layout` takes the slot from the
lead monitor. Each secondary presentation owns its own scene copies and
removes a copy when its source disappears.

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

## Tags (`include/tam-pane/tags.h`)

- **`tp_tags_t`:** a 32-bit mask; tags 1 to 9 are bits 0 to 8.
- **`tp_tagview`:** two slots (current and previous) and the index of the
  current one.
  - `show` swaps to the other slot and sets it.
  - `back` swaps.
  - `toggle` edits the current slot.
- **Refusals in one place:** an empty view, or showing the view already
  shown, is refused.
- **Visibility:** a mapped ordinary window on an active desktop output uses
  `tags & current`. Visible scratchpad and pinned floating windows stay on
  their home monitor.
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
  of the find. Layout is O(n). A layout slot may outlive a monitor or share a window
  with other slots. A single leaf pointer on the client cannot cover them all.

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


The server coalesces dirty monitors through one deferred job. It reconciles
membership before placing tiles and synchronizes secondary presentations
after the batch. Dwindle uses the split tree above. Master, scroller and
monocle keep ordered collections. Repeated membership searches can cost
O(n²) per reconciliation. The small-window measurements in
[R6](../reviews/R6-c-refactor.md) support keeping these structures.

## Rendering and protocol storage

| Structure | Owner and lifetime | Reason |
|---|---|---|
| Scene entry and paint arrays | Per-output state in `backend/scene.c`, reused by `scene_paint.c` | Grow geometrically with checked arithmetic. A failed collection never presents a partial stack. |
| Damage ring and swapchain | Output render state, released on output destruction | Buffer reuse needs damage accumulated since that particular buffer was last drawn. |
| KMS framebuffer cache | Buffer addons in `backend/kms_fb.c` | Reuse imports and remember rejected buffers until destruction. |
| Seat key and button maps | `wire/seat.c` and `seat_pointer.c` | Fixed evdev ranges permit constant-time state tests without allocating per transition. |
| Capture targets and jobs | `wire/capture.c` with requests in `capture_protocol.c` | Sessions and frames retain targets independently. A vanished target stops new capture. |
| Queued events | Server event queue in `events.c` | A bounded batch gives I/O time between hooks that generate further events. |

See [platform objects](platform.md), [backend](backend.md),
[renderer](renderer.md), [nested transport](nested.md) and
[wire resources](wire-server.md) for their lower-level contracts.
