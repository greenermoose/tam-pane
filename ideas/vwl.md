# vwl

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; dynamic tiling (`master`/`stack` and tabbed layouts, per-workspace layout state, fullscreen, centered child dialogs) with virtual outputs that split physical monitors into independent named regions.
- **Language, config & size:** C; configured by editing `config.def.h` and recompiling (`dwl` style). Exact line count not verified via search.
- **License & status:** Derivative of `dwl` (packaging/lineage reports GPL-3.0-or-later, MIT, and CC0-1.0 across files; check root `LICENSE` directly). Status/activity date not verified via search.
- **Foundation / base:** `wlroots` (targets 0.20), `wayland-server`, `xkbcommon`, `libinput`, `pixman`, optional `xcb`/`xcb-icccm` for XWayland.
- **Repository:** `https://github.com/wegel/vwl`
- **Scope:** `dwl` fork focused on splitting ultrawide/large physical monitors into independent virtual outputs, physical cursor continuity across gaps using monitor millimeter dimensions (`x_mm`/`y_mm`), and workspace restoration on reconnect, paired with `vwlctl` IPC (`get-state`, `subscribe`).

## Ideas worth taking

- **Virtual outputs splitting one physical monitor into named regions.** `consider` *(especially relevant for ultrawide displays)*.
  - Each region gets its own independent workspace/stack, and reconnecting a display remembers and restores workspaces back to their previous regions. Could be modeled cleanly inside `tam-pane`'s pure layout geometry without changing Wayland outputs.
- **Physical cursor continuity using monitor dimensions (`x_mm`/`y_mm`).** `consider` *(multi-monitor polish)*.
  - Translating pointer crossings across gaps using physical millimeters avoids cursor jumps when pairing monitors of different sizes or DPIs.
- **State query + event subscription IPC (`vwlctl get-state` / `subscribe`).** `adopt` *(already in `tam-pane 0.8.42` via line-based `tam-pane msg` Unix-socket IPC)*.
  - Keeping a tiny CLI companion that queries state and subscribes to events lets `tam-dock` and scripts stay decoupled from compositor internals.
- **Centered child dialogs.** `consider` *(usability detail for floating/transient rules)*.
  - Placing modal/child dialogs centered over their parent keeps context obvious without manual dragging.
- **Per-workspace layout state.** `adopt` *(already in `tam-pane 0.8.42`: all 4 layouts are remembered per tag)*.

## Things to avoid

- **Recompile-only configuration (`config.def.h`).** `tam-pane 0.8.42` uses embedded Lua 5.5 with live reload and safety limits.
- **`wlroots`, `pixman`, `xkbcommon`, and XWayland dependencies.** `tam-pane` runs directly on `libtam` + Mesa + `libinput` with XWayland retired.

## Where to look

- `https://github.com/wegel/vwl` (repository README covering virtual outputs, `x_mm`/`y_mm` cursor continuity, `vwlctl`, and NVIDIA/XWayland notes)
