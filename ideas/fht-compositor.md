# fht-compositor

*Notes from source: https://github.com/nferhat/fht-compositor, read at commit `046381d` (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, dynamic (dwm/Awesome/xmonad-inspired; 9 workspaces per output, master/stack and BSP/spiral tree layouts).
- **Language / config / size:** Rust (edition 2021, workspace version `26.9.0`); TOML config (`res/compositor.toml`, `fht-compositor-config/`). About 33,297 lines of Rust across `src/`, `fht-compositor-config/src/`, and `fht-compositor-ipc/src/`, plus a separate GTK share-picker crate (`fht-share-picker/`).
- **License & status:** GPL v3 (`LICENSE`, `Cargo.toml`); active.
- **Foundation / base:** Smithay (pinned git rev in `Cargo.toml`), `calloop`, `fht-animation`, `egui`/`egui_glow`, optional `pipewire`, `zbus`, and `tracy-client`.
- **Repository:** https://github.com/nferhat/fht-compositor
- **Scope:** Featureful dynamic tiling Wayland compositor with JSON IPC/subscription, screencast portal + share picker, blur/shadows/animations, and an embedded reload-status overlay.

## Ideas worth taking

- **Arena-allocated BSP/spiral tree with pure unit tests.** `adopt`.
  - `src/space/tree.rs` stores BSP nodes in a flat `Vec<Node>` indexed by `usize` (pre-sized to `2 * len - 1`), handles `BinaryTree` and `SpiralTree` with gap math inside `split_leaf()`, and ships pure geometry unit tests (`correct_sizes`, `correct_locs_for_spiral`, `correct_sizes_with_gaps`). Directly matches `tam-pane`'s pure-layout, C17-friendly design (flat array, no pointer chasing, easy unit tests).
- **Preserving transient per-workspace layout tweaks across live config reload.** `consider`.
  - `src/space/workspace.rs` tracks `has_transient_layout_changes` so `reload_config()` updates shared config/gaps/layouts without overwriting interactive `mwfact` or `nmaster` adjustments the user already made on a workspace. Useful reference for `tam-pane`'s per-tag layout memory on Lua reload.
- **Typed JSON IPC schema export and event subscription.** `consider`.
  - `fht-compositor-ipc/src/lib.rs` defines `Request`, `Response`, `Event`, and `Action` with `JsonSchema` derivation (`print_schema()`). `src/ipc/subscribe.rs` diffs window, workspace, and space snapshots (`window_changed`, `workspace_changed`) before broadcasting events to subscribers. While `tam-pane 0.8.42` stays line-based over a Unix socket (`tam-pane msg`), diffed event emission and a documented command schema are worth keeping in mind for `tam-dock`.
- **Interactive surface-pick grab.** `consider`.
  - `src/input/pick_surface_grab.rs` implements a one-shot pointer grab for `PickWindow` and `PickLayerShell` IPC requests, returning the clicked window ID or layer namespace while aborting safely (`unset()` -> `Cancelled`) if the session locks or the grab is cancelled.
- **VRR-aware frame clock with early-vblank guard.** `consider`.
  - `src/frame_clock.rs` (inspired by Niri) stores `refresh_interval_ns` and `last_presentation_time`; when `now <= last_presentation_time` it shifts forward one interval to handle early vblank events, and when VRR is enabled and more than one frame has elapsed it permits immediate presentation.
- **FBO snapshot closing animation.** `reject` (unless placed behind the narrow effects interface).
  - `src/space/closing_tile.rs` renders closing tiles into an offscreen texture (`render_to_texture`) and scales/fades them out, falling back to a red solid rect on failure. Unnecessary GPU work for `tam-pane`'s energy-first core.
- **Embedded `egui` config-reload toast.** `reject`.
  - `src/config/ui.rs` embeds an 800×640 `egui` surface inside the compositor to display reload success/errors. UI overlays belong in `tam-dock` (D287), not inside the compositor.

## Things to avoid

- **Oversized monolithic modules.** `src/space/workspace.rs` is 2,543 lines and `fht-compositor-config/src/lib.rs` is 1,977 lines — far beyond `tam-pane`'s ~800-line module budget.
- **Heavy toolkit and daemon dependencies inside the compositor.** `Cargo.toml` pulls in `egui`, `egui_glow`, `pipewire`, `zbus`, `tracy-client`, `png`, and `fht-share-picker`. Conflicts with `tam-pane`'s minimal `libtam` + Mesa + direct `libinput` footprint.
- **Unsafe enum transmutation.** `src/input/pick_surface_grab.rs` uses `unsafe { std::mem::transmute(...) }` to convert Smithay's `Layer` and `KeyboardInteractivity` enums into IPC enums, enabled globally by `missing_transmute_annotations = "allow"` in `Cargo.toml`.
- **Global atomic ID counters.** `src/space/workspace.rs` uses `static WORKSPACE_IDS: AtomicUsize` — minor in Rust, but `tam-pane` keeps ID counters inside instance state (zero globals).
- **Subtle mirror drift in manual IPC diffing.** `src/ipc/subscribe.rs` accidentally swaps `active_idx: space.primary_monitor_idx()` and `primary_idx: space.active_monitor_idx()` when constructing the IPC `Space` snapshot — a cautionary example of keeping redundant mirror structs by hand.
- **Default-on visual effects.** Blur (`src/renderer/blur/`), shadows (`src/space/shadow.rs`), rounded-window shaders, and closing-tile FBO animations add continuous GPU/shader complexity at odds with `tam-pane`'s energy-first design.

## Where to look

- `src/space/tree.rs` (arena BSP/spiral tree and unit tests)
- `src/space/workspace.rs` (`has_transient_layout_changes`, `reload_config`, `refresh`)
- `src/frame_clock.rs` (`FrameClock::next_presentation_time`)
- `fht-compositor-ipc/src/lib.rs` (`Request`, `Response`, `Event`, `Action`, `print_schema`)
- `src/ipc/subscribe.rs` (`start_subscribing`, `refresh_ipc_windows`, `refresh_ipc_workspaces`)
- `src/input/pick_surface_grab.rs` (`PickSurfaceGrab`)
- `src/config/ui.rs`, `src/space/closing_tile.rs`
- `Cargo.toml`
