# sxwm

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11, dynamic (dwm-inspired master-stack, monocle, fullscreen, and floating).
- **Language / config / size:** C (~98.9%) and Makefile (~1.1%); plain-text config `~/.config/sxwmrc` (template in `/usr/share/sxwmrc`) with live reload; exact line count not checked via web search.
- **License & status:** GPL-3.0; active.
- **Foundation / base:** Xlib (`libX11`), Xinerama, XCursor.
- **Repository:** https://github.com/uint23/sxwm
- **Scope:** Simple, lightweight X11 dynamic tiling WM inspired by `dwm`, `tinywm`, and `sowm`, offering 9 workspaces, scratchpads, window swallowing, floating edge snapping, and mouse move/swap/resize without recompiling.

## Ideas worth taking

- **Live config reload without restarting the WM.** `adopt` (already in `tam-pane 0.8.42`).
  - Updating keybindings, gaps, borders, and colors immediately without killing client windows is a core `tam-pane` workflow via live Lua 5.5 reload.
- **Window swallowing rules.** `consider`.
  - Replacing a spawning terminal with a launched GUI app (and restoring it on close) is a popular minimalist convenience. Needs careful Wayland-safe matching (no brittle X11 PID/tree assumptions) if ever considered.
- **Floating edge snapping.** `consider`.
  - Light magnetic snapping when dragging floating windows toward screen edges makes floating scratchpad/dialog placement tidy without affecting tiled layouts.
- **9 workspaces and scratchpad support.** `adopt` (already in `tam-pane 0.8.42`).
  - `tam-pane 0.8.42` already provides 9 tags (with Set/Mirror/Omarchy multi-display modes) and a floating scratchpad.

## Things to avoid

- **Xlib / Xinerama coupling.** Relies on legacy `libX11` and `Xinerama`; `tam-pane` uses its own Wayland server on `libtam` + Mesa + direct `libinput` with no XWayland.
- **Flat bespoke key-value config parser (`sxwmrc`).** Works for simple settings but cannot express composable rules, bindings, or helpers as cleanly as `tam-pane`'s budgeted Lua 5.5 sandbox.

## Where to look

- Repository: https://github.com/uint23/sxwm
- Config template cited in docs: `~/.config/sxwmrc`, `/usr/share/sxwmrc`
