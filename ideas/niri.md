# niri

*Notes from source: https://github.com/niri-wm/niri, read at commit `5e10102` (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; scrollable-tiling compositor where windows sit in columns on an infinite horizontal strip, with dynamic workspaces stacked vertically per monitor and a zoomed-out overview.
- **Language, config & size:** Rust (edition 2021, version `26.4.0`); KDL live-reloading config (`niri-config`); about 92,300 lines in `src/`, 10,600 in `niri-config/`, and 3,000 in `niri-ipc/`.
- **License & status:** GPL v3 or later (`LICENSE`, `Cargo.toml`); active and widely daily-driven.
- **Foundation / base:** Smithay (pinned git rev in `Cargo.toml`), `calloop`, `pango`/`pangocairo`, `pipewire`, `libinput`, `zbus`, `serde_json`, `knuffel`/`miette`. Integrates Xwayland externally via `xwayland-satellite`.
- **Repository:** `https://github.com/niri-wm/niri`
- **Scope:** ground-up scrollable tiling with per-monitor dynamic workspaces, gestures, tabs, overview, screencasting tools, and strong testing.

## Ideas worth taking

- **Scrollable tiling.** `adopt` *(P3, 0.2.4; in `tam-pane 0.8.42` as the `scroller` layout)*.
  - Columns on a strip where opening a window never resizes existing ones; `niri` remains the reference for feel, view offsets, and gesture handling.
  - Source: `src/layout/scrolling.rs`.
- **Restore previous column on short-lived column removal.** `consider` *(easy polish for `tam-pane`'s `scroller` layout)*.
  - `activate_prev_column_on_removal` stores the prior view offset when a column opens to the right and immediately closes with no focus change in between, jumping back cleanly instead of stranding focus on the next column.
  - Source: `src/layout/scrolling.rs`.
- **Dynamic workspaces per monitor, created and removed as needed.** `consider` *(relates to how `tam-pane`'s 9 tags appear to `tam-dock`)*.
  - Each monitor keeps an independent vertical stack with always one trailing empty workspace, preserved across monitor disconnect/reconnect.
  - Source: `README.md`, `src/layout/monitor.rs`.
- **An overview that zooms out to all workspaces.** `consider` *(after 0.8.42)*.
  - Zooms out workspaces with drag-and-drop across workspaces and keeps `top`/`overlay` layers unzoomed.
  - Source: `src/layout/monitor.rs`, `docs/wiki/Overview.md`.
- **Careful, well-documented configuration with validation errors shown on screen.** `adopt` *(P2, 0.1.4; in `tam-pane` via Lua validation + live reload — keep rendering outside Pango/Cairo)*.
  - Shows a non-blocking banner on reload error (and can be disabled); `niri` renders it with `pangocairo`, whereas `tam-pane` should notify via IPC/`tam-dock` or its existing overlay path.
  - Source: `src/ui/config_error_notification.rs`, `niri-config/src/lib.rs`.
- **Screencast of single windows through the portal.** `adopt` *(P3, 0.2.1)*.
  - Supports monitor and window screencasting via `xdg-desktop-portal-gnome` + PipeWire, plus `ext-image-copy-capture` and `wlr-screencopy`.
  - Source: `docs/wiki/Screencasting.md`.
- **Dynamic screencast target, block-out rules, and windowed fullscreen.** `consider` *(practical screencast polish)*.
  - Lets a live cast switch target window/monitor (or go blank when closed), masks sensitive windows/layers as solid black (`block-out-from`), marks cast targets (`is-window-cast-target`), and fakes fullscreen state inside a tiled size (`toggle-windowed-fullscreen`).
  - Source: `docs/wiki/Screencasting.md`.
- **VRR-aware frame clock.** `consider` *(compare with `tam-pane`'s idle-free rendering)*.
  - When VRR is enabled and more than one refresh interval has elapsed since last presentation, `FrameClock::next_presentation_time` returns immediately instead of snapping to the next quantized vblank.
  - Source: `src/frame_clock.rs`.
- **Property-based and visual snapshot testing.** `consider` *(strong fit for `tam-pane`'s pure layouts)*.
  - Uses randomized property tests, `insta` snapshot tests, and `niri-visual-tests` to verify layout and rendering invariants.
  - Source: `Cargo.toml`, `README.md`.

## Things to avoid

- **KDL configuration.** Fine for `niri`, but `tam-pane` uses embedded Lua 5.5 under a strict watchdog.
- **Giant layout files.** `src/layout/scrolling.rs` is 5,793 lines and `src/layout/monitor.rs` is 2,257 lines; `tam-pane` keeps modules <= ~800 lines.
- **JSON IPC and `serde` stack.** `niri-ipc` (3,000 lines) speaks JSON-per-line with `serde_json`; `tam-pane` uses a simpler line-based Unix-socket IPC (`tam-pane msg`) with no JSON library.
- **Pango/Cairo inside the compositor.** Used in `src/ui/config_error_notification.rs`; `tam-pane` avoids heavyweight text-layout libraries in core.

## Where to look

- `src/layout/scrolling.rs` (column strip, `ViewOffset`, `activate_prev_column_on_removal`)
- `src/layout/monitor.rs` (per-monitor dynamic workspaces and overview progress)
- `src/frame_clock.rs` (presentation pacing and VRR immediate wake)
- `src/ui/config_error_notification.rs` (on-screen reload error banner)
- `niri-config/src/lib.rs` (split `Config`/`Part` merging for includes)
- `niri-ipc/src/lib.rs` (request/reply vs. `EventStream` socket model)
- `docs/wiki/Overview.md` and `docs/wiki/Screencasting.md`
