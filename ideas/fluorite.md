# Fluorite

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11, dynamic master-tiling layouts (cascade, dwm-inspired, centered, and stacked; CSV metadata also mentions scrolling layouts, though search results described stacked/centered/cascade/dwm).
- **Language / config / size:** C, plain Make; configured with `~/.config/fluorite/fluorite.conf` parsed via `libconfuse`; exact line count not checked via web search.
- **License & status:** No explicit open-source license file found in GitHub search results (treat as unlicensed/unknown until checked directly); active (per CSV).
- **Foundation / base:** Raw Xlib (`libX11`) + `libconfuse`.
- **Repository:** https://github.com/L0Wigh/Fluorite
- **Scope:** Lightweight, keyboard-centric X11 dynamic tiling WM featuring cascade, centered, stacked, and `dwm`-style layouts, dynamic scratchpads, window swallowing, XMonad-style multi-monitor hot-plugging, and Polybar IPC integration.

## Ideas worth taking

- **Centered master and cascade layouts as reference.** `consider`.
  - Centered layouts shine on ultrawide monitors by placing the primary window in the center flanked by side stacks; cascade offers a predictable fallback for dense transient stacks. Worth weighing against `tam-pane 0.8.42`'s 4 layouts (`dwindle`, `master`, `scroller`, `monocle`).
- **Dynamic scratchpads.** `adopt` (already in `tam-pane 0.8.42`).
  - `tam-pane 0.8.42` already provides a floating scratchpad.
- **External bar IPC (Polybar pattern).** `adopt` (already in `tam-pane 0.8.42` via `tam-dock` and `tam-pane msg`, D287).
- **Window swallowing.** `consider`.
  - Like `sxwm`, hides spawning terminals while a launched child GUI runs. Keep Wayland-safe if ever revisited.
- **Selectable starter config profiles (standard vs developer).** `consider`.
  - `Fluorite`'s `Makefile` offers predefined config profiles copied to `~/.config/fluorite/fluorite.conf` — a nice onboarding pattern for documented Lua examples without bloating the compositor.

## Things to avoid

- **Missing explicit license.** Without a confirmed license file, never copy code from Fluorite; treat notes strictly as design ideas.
- **Adding `libconfuse` for config parsing.** Unnecessary dependency; `tam-pane` already embeds budgeted, live-reloaded Lua 5.5.
- **Xlib / X11-only architecture.** Incompatible with `tam-pane`'s Wayland-only `libtam` + Mesa + direct `libinput` stack (no XWayland).

## Where to look

- Repository: https://github.com/L0Wigh/Fluorite
- Build and config cited in search results: `Makefile`, `~/.config/fluorite/fluorite.conf`
