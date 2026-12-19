# zwm

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11, dynamic BSP tree (default BSP, master, stack, grid, monocle, three-column, and deck layouts applied per desktop).
- **Language / config / size:** C; runtime config (`zwm.conf` per CSV metadata) with on-the-fly hot-reloading and window rules; claims ~2 MB memory footprint; exact line count not checked via web search.
- **License & status:** BSD-2-Clause; active.
- **Foundation / base:** XCB (direct X11 protocol binding).
- **Repository:** https://github.com/Yazeed1s/zwm
- **Scope:** Minimal, opinionated BSP-tree tiling WM for X11 with independent per-monitor virtual desktops, mouse drag-and-drop node swapping/resizing, hot-reloadable config, subset EWMH/ICCCM, and external status-bar compatibility.

## Ideas worth taking

- **Per-desktop layout selection with small footprint.** `adopt` (already in `tam-pane 0.8.42`).
  - Each desktop/tag tracks its own layout mode and window structure. `tam-pane 0.8.42` remembers its 4 layouts (`dwindle`, `master`, `scroller`, `monocle`) per tag and keeps modules small and lightweight.
- **BSP node operations (flip, swap, drag-and-drop partition resize).** `consider`.
  - Allowing users to flip or swap subtrees and drag internal split boundaries directly maps nicely onto `dwindle` / binary-split layouts if kept as pure tree operations.
- **Three-column and deck layouts as reference.** `consider`.
  - Adding `three-column` or `deck` (stacked cards showing the focused window over a faint pile) is worth evaluating on ultrawide/small screens against `tam-pane`'s existing 4-layout set before expanding complexity.
- **Independent per-monitor workspaces by default.** `adopt` (already in `tam-pane 0.8.42`).
  - Supported via `tam-pane`'s Set/Mirror/Omarchy multi-display tag modes.
- **External status bar integration.** `adopt` (already in `tam-pane 0.8.42` via `tam-dock`, D287).

## Things to avoid

- **Mixing multiple unrelated layout modes into one mutable BSP tree.** Keep layout math pure and decoupled per layout module (`<= ~800` lines each) rather than twisting a single BSP structure to impersonate master/grid/deck/monocle.
- **XCB / X11-only design.** `tam-pane` is Wayland-only on `libtam` + Mesa + direct `libinput` with no XWayland.

## Where to look

- Repository: https://github.com/Yazeed1s/zwm
- Config file (per CSV metadata): `zwm.conf`
