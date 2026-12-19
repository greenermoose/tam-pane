# gTile

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** GNOME Shell extension (Wayland + X11); manual grid-overlay placement (configurable rows/columns, resize presets like halves/thirds/quadrants, optional auto-tile/autogrow, margins/insets).
- **Language / config / size:** TypeScript/JavaScript (GJS) for GNOME Shell; exact SLOC not verified via search.
- **License & status:** GPL-2.0-or-later; maintained open-source GNOME Shell extension.
- **Foundation / base:** GNOME Shell / Mutter (not a standalone compositor).
- **Repository:** https://github.com/gTile/gTile
- **Scope:** Interactive grid-snapping overlay for stacking GNOME desktops, aimed especially at large or multi-monitor setups.

## Ideas worth taking

- **Fast keyboard/preset placement for floating windows.** `consider`.
  - For windows deliberately kept floating (outside the 4 tiled layouts `dwindle`, `master`, `scroller`, `monocle`), simple preset commands (left/right half, centered, quadrant) exposed through `tam-pane msg` or Lua bindings are cheap and predictable without introducing an overlay grid engine.
- **Configurable inner gaps and outer insets.** `adopt` (standard tiling geometry knob).
  - Straightforward arithmetic in pure layout code.

## Things to avoid

- **Manual cell-by-cell grid overlay as the primary workflow.** Requires extra pointer clicks or grid navigation for every window; `tam-pane 0.8.42` is dynamic/automatic tiling first.
- **GNOME Shell extension coupling.** `tam-pane` owns its Wayland server on `libtam` with a separate `tam-dock` shell.

## Where to look

- https://github.com/gTile/gTile (exact internal file paths not verified; README covers grid schemes, presets, and insets)
