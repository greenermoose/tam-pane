# instantWM

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Both X11 and Wayland (`instantwm-x11` and `instantwm-wayland`); hybrid manual/dynamic where tiling and floating are both treated as first-class modes, with tags, edge-anchored scratchpads, and an overview mode.
- **Language / config / size:** Rust (modern rewrite from an original C `dwm` fork; GitHub reports ~97% Rust, Edition 2024); shared TOML config (`~/.config/instantwm/config.toml`) across X11 and Wayland; exact line count not checked via web search.
- **License & status:** MIT License; active.
- **Foundation / base:** Dual backend — Xlib/XCB on X11 and its own Wayland backend using `libudev`, `libseat`, `libinput`, `libgbm`, `libxkbcommon`.
- **Repository:** https://github.com/instantOS/instantWM
- **Scope:** Window manager/compositor for instantOS targeting blended keyboard-and-mouse workflows, multi-monitor tag parity across X11 and Wayland, built-in status bar (`i3status-rust` compatible), system tray, animations, and edge-anchored scratchpads.

## Ideas worth taking

- **Own Wayland backend without `wlroots` or `smithay`.** `adopt` (already in `tam-pane 0.8.42`).
  - Like `tam-pane` (on `libtam` + Mesa + direct `libinput`), `instantWM` opts to own its Wayland server layer directly on `libudev`/`libseat`/`libinput`/`libgbm` instead of inheriting a large compositor framework's opinions.
- **Edge-anchored scratchpads.** `consider`.
  - Anchoring floating scratchpads cleanly to a chosen screen edge (top/bottom/left/right) with predictable sizing/reveal could refine `tam-pane 0.8.42`'s existing floating scratchpad without adding compositor bloat.
- **Overview mode and direct tag drag-and-drop.** `consider`.
  - Blended mouse+keyboard workflows (dragging a window directly onto another tag indicator or toggling a brief overview) are convenient; evaluate whether any overview belongs in `tam-pane`'s narrow effects interface or stays unnecessary for energy-first idle operation.
- **Color-coded borders for focus/sticky states.** `consider`.
  - Clear, static border colors signaling focus/floating/sticky/chord states communicate mode instantly at zero extra frame cost.

## Things to avoid

- **Built-in status bar and system tray inside the compositor.** `instantWM` integrates its bar and tray directly; `tam-pane` separates all bar, menu, and panel UI into `tam-dock` (D287).
- **Maintaining dual X11 + Wayland backends.** Keeping feature parity across X11 and Wayland multiplies code and edge cases; Tamlinux is Wayland-only with XWayland retired.
- **Rust toolchain & `libxkbcommon` dependency.** Conflicts with `tam-pane`'s C17 + plain Make + zero-`xkbcommon` stack.

## Where to look

- Repository: https://github.com/instantOS/instantWM
- Docs site cited in search results: https://instantos.io
- Config path: `~/.config/instantwm/config.toml`
