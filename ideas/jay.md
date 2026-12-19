# Jay

*Notes from source: https://github.com/mahkoh/jay, read at commit `26cca10` (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, manual (i3-like split containers, tabbed/stacked "mono" mode, floating windows, workspaces).
- **Language / config / size:** Rust (edition 2024, version `1.15.0` in `Cargo.toml`); TOML config (`~/.config/jay/config.toml`) or compiled Rust shared library (`jay-config/`). About 286,254 lines of Rust in `src/`, plus 13,630 lines in `jay-config/src/` and 18,625 lines in `toml-config/src/`.
- **License & status:** GPL v3 only (`Cargo.toml`, `LICENSE`); active (`release-notes.md` shows `1.15.0` plus unreleased features).
- **Foundation / base:** its own implementation of the Wayland wire protocol (`wire/`, `src/wire.rs`), DRM/KMS/input backends, Vulkan (`ash`) and OpenGL renderers, `io_uring`, optional XWayland, with no wlroots or libwayland.
- **Repository:** https://github.com/mahkoh/jay
- **Scope:** Full-featured i3-like Wayland compositor with strong HDR/color-management support, multi-GPU, screen sharing, auto-generated TOML config spec, built-in `egui` control center, and custom protocol codegen.

## Ideas worth taking

- **Proof that a compositor can own its whole stack.** `consider` as a reference (P6; `tam-pane 0.8.42` already runs its own Wayland server on `libtam` + Mesa + direct `libinput`).
  - Jay runs without wlroots or libwayland across `src/backends/`, `src/gfx_apis/`, `src/libinput/`, and `src/evdev/`.
- **Its own Wayland wire-protocol implementation.** `consider` (P6, 0.6.x).
  - Protocol interfaces live as concise text definitions in top-level `wire/` and are compiled via `xml-to-wire/` and `wire-to-xml/` into `OUT_DIR/wire/mod.rs`, included by `src/wire.rs` (note: corrects the earlier starter path `src/wire/`, which does not exist in the repo).
- **Centralized client quirks table.** `adopt`.
  - `src/bugs.rs` collects per-client workarounds (`APP_ID_BUGS`, `COMM_BUGS`) in one tiny 64-line file — e.g., `immediate_configure` for `bemenu-run`/`wmenu-run`, `respect_min_max_size` for `chromium`, and minimum size overrides for `Alacritty` — instead of scattering app-ID checks across layout and shell handlers.
- **Dual-timeout transactions with honest hit-test tradeoff docs.** `consider`.
  - `src/transactions.rs` and `book/src/configuration/transactions.md` separate `transaction-timeout` (delay showing a layout change, default 50 ms) from `configure-timeout` (stop holding back further updates to one slow window, default 50 ms), and explicitly warn that long timeouts make visible windows lag behind mouse hit-testing.
- **Built-in decaying damage visualizer.** `consider`.
  - `src/damage.rs` (`DamageVisualizer`) records damaged rects with timestamps, decays them over a configurable duration (default 2 s, capped at `MAX_RECTS` = 100,000), and renders non-overlapping age-faded overlays. Great debug aid for verifying `tam-pane`'s energy-first rule that an idle desktop draws zero frames.
- **Parametric HDR and color-management design.** `consider`.
  - `src/cmm/` (`cmm_description.rs`, `cmm_eotf.rs`, `cmm_primaries.rs`, `cmm_luminance.rs`, `cmm_transform.rs`, `cmm_manager.rs`) and `book/src/hdr.md` implement `wp_color_manager_v1` (opt-in, parametric descriptions only, no ICC profiles), BT.2020 + PQ HDR10, EDID native gamut mapping, per-output blend space (`srgb` vs `linear`), 10-bit/16f framebuffers, and HDR10 PNG (`cICP` chunk) screenshots. Notably, Jay limits all of this to its Vulkan renderer — OpenGL does not support it — which informs how far `tam-pane`'s GLES2 renderer should go.
- **Auto-generated config schema, debounced reload, and composable actions.** `consider`.
  - `book/src/configuration/index.md` documents inotify reload with a 400 ms debounce that skips reloading when file contents are unchanged, a generated JSON Schema (`toml-spec/`), and reusable `$named` / array actions bounded by `max_action_depth` (default 16) to stop cycles.
- **Injected Rust shared-library config (`jay-config`).** `reject`.
  - `Cargo.toml` pulls in `libloading` so users can configure Jay with compiled `.so` plugins. Conflicts with `tam-pane`'s safe, sandboxed Lua 5.5 configuration (instruction budget, wall-clock deadline, memory cap).

## Things to avoid

- **Massive scope and code size.** Over 286k lines of Rust in `src/` alone (plus 32k across config crates) — orders of magnitude beyond `tam-pane`'s small single-purpose module architecture.
- **In-compositor GUI toolkit, font stack, and database.** `Cargo.toml` and `src/` pull in `egui`, `egui_tiles`, `tiny-skia`, `pango`, `fontconfig`, `sqlite`, `pipewire`, `dbus`, `xwayland`, and `io_uring`. Conflicts with `tam-pane`'s minimal stack and keeping panels/UI in `tam-dock` (D287).
- **Full-replace config footgun.** As `book/src/configuration/index.md` warns, once `config.toml` exists it replaces the entire built-in config — an empty file leaves zero shortcuts, not even quit. `tam-pane` should preserve safe fallback bindings or validate before swap.
- **Dual Vulkan + OpenGL renderer maintenance.** Carrying two full rendering backends doubles color-management and shader work; `tam-pane` stays on one clean Mesa EGL/GLES2/GBM path.
- **Compiled shared-library configuration.** Native `dlopen`/`libloading` config has no sandboxing, deadline, or memory limit.

## Where to look

- `src/wire.rs`, `wire/`, `xml-to-wire/`, `wire-to-xml/`
- `src/backends/`, `src/gfx_apis/`
- `src/bugs.rs` (`APP_ID_BUGS`, `COMM_BUGS`)
- `src/transactions.rs`, `src/tree_serial_groups.rs`, `book/src/configuration/transactions.md`
- `src/damage.rs` (`DamageVisualizer`)
- `src/cmm/`, `book/src/hdr.md`
- `book/src/configuration/index.md`, `toml-spec/`, `Cargo.toml`, `release-notes.md`
