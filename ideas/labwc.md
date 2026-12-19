# labwc

*Notes updated from starter notes and repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; Openbox-like stacking compositor with snap actions only (explicitly stacking, no tiling engine).
- **Language / config / size:** C (Meson build); Openbox-style XML config (`rc.xml`, menus, `themerc`). Exact SLOC not verified via search.
- **License & status:** GPL-2.0; actively developed lightweight stacking compositor.
- **Foundation / base:** wlroots, Pango/Cairo (`pangocairo`) for SSD/menu/OSD text rendering, optional XWayland.
- **Repository:** https://github.com/labwc/labwc
- **Scope:** Minimal, standards-focused Openbox-inspired Wayland stacking compositor with crisp server-side decorations, scaled font/image buffers for HiDPI, and strong Wayland protocol coverage.

## Ideas worth taking

- **Very careful protocol coverage for a small C codebase.** `adopt` as a reference (originally noted at P3; XWayland is retired in `tam-pane 0.8.42`, so only Wayland protocol coverage applies).
  - `labwc` is a practical reference for keeping Wayland protocol handling disciplined and well-tested inside a compact C project.
- **Clear code layout, one subsystem per directory.** `adopt`.
  - Mirrors `tam-pane`'s C17 rule of small, single-purpose modules (<= ~800 lines) with zero global state.
- **Server-side decorations drawn without Pango, using a simple font rendering path.** `consider` (originally noted at P5, titles without Pango).
  - *Correction from web search (2026-12-19):* `labwc` itself actually uses **Pango and Cairo** (`pangocairo`) for SSD, menu, and OSD text (along with scaled buffer abstractions for HiDPI), not a Pango-less path. Keep the idea of Pango-less title rendering on `tam-pane`'s own stack as a separate `consider` item, and use `labwc` only as a reference for HiDPI scaled SSD buffer handling.

## Things to avoid

- **XML configuration.** Verbose and awkward to script compared to `tam-pane 0.8.42`'s sandboxed, live-reloaded Lua 5.5 config.
- **wlroots, Pango/Cairo, and XWayland dependencies.** `tam-pane` uses its own Wayland server on `libtam` + Mesa + direct `libinput` (no wlroots, pixman, xkbcommon, or XWayland).
- **In-compositor root/context menus.** `tam-pane` delegates bars, menus, and panels to `tam-dock` over line-based Unix-socket IPC (`tam-pane msg`).

## Where to look

- https://github.com/labwc/labwc
- `src/` (`theme.c`, `view.c`, `menu.c`, `osd.c` — organized by subsystem)
- `include/`, `protocols/`, `docs/` (man pages: `labwc`, `labwc-config`, `labwc-theme`)
