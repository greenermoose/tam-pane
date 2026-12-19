# Tiling Shell

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** GNOME Shell extension (Wayland + X11); FancyZones-style custom zone layouts with a Windows 11-style Snap Assistant, multi-zone spanning, per-workspace layouts, and optional auto-tiling into the nearest vacant zone.
- **Language / config / size:** TypeScript/JavaScript (GJS) for GNOME Shell; exact SLOC not verified via search.
- **License & status:** GPL-3.0; actively maintained across GNOME 40–51+.
- **Foundation / base:** GNOME Shell / Mutter (not a standalone compositor).
- **Repository:** https://github.com/domferr/tilingshell
- **Scope:** Zone-based window snapping and layout editor layered onto GNOME Shell, with multi-monitor support across differing scales and resolutions.

## Ideas worth taking

- **Per-workspace/per-monitor layout assignment across mixed scales.** `adopt` (already in `tam-pane 0.8.42` with 4 layouts remembered per tag and Set/Mirror/Omarchy multi-display modes).
  - Remembering layout choices independently keeps mixed-resolution and multi-output setups predictable.
- **Spanning adjacent slots or filling the nearest vacant slot.** `consider`.
  - Worth thinking about only if `tam-pane` ever explores floating snap zones; not needed for its current dynamic layouts (`dwindle`, `master`, `scroller`, `monocle`).

## Things to avoid

- **Graphical zone layout editor and Windows 11-style Snap Assistant overlays inside the compositor.** Adds UI widgets, continuous hover rendering, and pointer-heavy workflows that conflict with `tam-pane`'s energy-first design, small C17 modules, and `tam-dock` separation.
- **GNOME Shell extension coupling.** Tiling belongs in `tam-pane`'s own Wayland server on `libtam`.

## Where to look

- https://github.com/domferr/tilingshell (exact internal file paths not verified; README covers custom layouts, Snap Assistant, and optional auto-tiling)
