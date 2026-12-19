# Qtile

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Both X11 and Wayland; dynamic with a large built-in layout catalogue (`Columns`, `MonadTall`, `MonadWide`, `Max`, `Stack`, `Bsp`, `Matrix`, `RatioTile`, `Tile`, `TreeTab`, etc.).
- **Language / config / size:** Python, configured directly in Python; exact line count not checked via web search.
- **License & status:** MIT License; active.
- **Foundation / base:** XCB (X11) and `wlroots` via Python bindings (`pywlroots`, `pywayland`) on Wayland, with optional XWayland support.
- **Repository:** https://github.com/qtile/qtile
- **Scope:** Full-featured, hackable standalone tiling WM and experimental/dual-backend Wayland compositor with remote scriptability, built-in bar/widgets, and a single config model across X11 and Wayland.

## Ideas worth taking

- **A wide layout catalogue** (`Columns`, `MonadTall`, `Bsp`, `Max`, `TreeTab`) as a checklist for our layouts. `consider` (0.2.4).
  - Useful reference list when reviewing whether `tam-pane 0.8.42`'s 4 per-tag layouts (`dwindle`, `master`, `scroller`, `monocle`) leave any genuine gap.
- **Lazy, composable key binding helpers** (`lazy.window.kill()`). `adopt` (0.1.1).
  - Defers action execution until an event fires; the same idea as Hyprland's dispatchers as values and a clean fit for `tam-pane`'s Lua 5.5 binding API and one-handed chord composer.
- **Unified IPC / command-shell introspection (`qtile cmd-obj` / command interface).** `adopt` (already in `tam-pane 0.8.42` via `tam-pane msg`).
  - Querying and driving WM state externally through one consistent object/command interface pairs cleanly with `tam-pane`'s line-based Unix-socket IPC and `tam-dock` (D287).
- **Single config across backends.** `reject` (not needed).
  - Qtile keeps X11 and Wayland in one codebase/config; Tamlinux is Wayland-only on `libtam` with XWayland retired.

## Things to avoid

- **Python in the compositor process.** Unbounded execution, GIL/GC pauses, and heavy runtime dependencies violate `tam-pane`'s C17 core and budgeted, non-blocking Lua 5.5 sandbox (instruction budget, wall-clock deadline, memory cap).
- **Bundling bar and widget UI inside the WM/compositor.** `tam-pane` keeps bars, menus, and panels out of the compositor in `tam-dock` (D287).
- **`wlroots` / `pywlroots` / XWayland dependency stack.** Conflicts with `tam-pane`'s own Wayland server on `libtam` + Mesa + direct `libinput`.

## Where to look

- Repository: https://github.com/qtile/qtile
- Key paths (from existing notes & search results): `libqtile/layout/`, `libqtile/lazy.py`
