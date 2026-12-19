# herbstluftwm

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; manual frame-splitting tiling (binary tree of frames supporting vertical, horizontal, grid, and max layouts inside frames) with dynamic monitor-independent tags (each tag has both tiling and floating layers).
- **Language, config & size:** C++ (with auxiliary scripts); no static config syntax—`autostart` is an executable script driving `herbstclient` live at runtime. Exact line count not verified via search.
- **License & status:** Simplified BSD License (BSD 2-Clause); active.
- **Foundation / base:** Xlib + GLib (from batch notes; search confirms C++ core and `herbstclient` runtime model).
- **Repository:** `https://github.com/herbstluftwm/herbstluftwm`
- **Scope:** Scriptable manual frame tiler with monitor-independent tags and an observable internal attribute tree (`attr` / `watch` / `--idle`).

## Ideas worth taking

- **Tags not bound to one monitor.** `consider` *(originally noted at 0.0.5; compare with `tam-pane 0.8.42`'s 9 tags and Set/Mirror/Omarchy multi-display modes)*.
  - Letting any monitor view any tag (moving it cleanly on selection) pairs well with laptops that dock and undock frequently.
- **An attribute tree over IPC (`get_attr`, `watch`, `--idle`) for scripts.** `consider` *(originally noted at 0.2.3; compare with `tam-pane 0.8.42`'s line-based `tam-pane msg` Unix-socket IPC)*.
  - Exposing structured state queries and change watchers lets `tam-dock` and user scripts react without polling—aligning well with `tam-pane`'s energy-first goal.

## Things to avoid

- **Manual frames as the only model.** `tam-pane 0.8.42` ships 4 dynamic layouts (`dwindle`, `master`, `scroller`, `monocle`) remembered per tag, plus a floating scratchpad.
- **C++ + GLib core dependency.** Unnecessary weight compared to `tam-pane`'s C17 + plain Make + `libtam` stack.
- **Spawning shell scripts for every config tweak or event.** `tam-pane` uses in-process, budgeted Lua 5.5 for config/rules/callbacks and reserves `tam-pane msg` for external control and `tam-dock`.

## Where to look

- `https://github.com/herbstluftwm/herbstluftwm` (repository README and docs)
- `https://herbstluftwm.org/` (official documentation for `herbstclient`, `attr`, `watch`, and tags)
- `src/monitormanager.cpp` and `src/tag.cpp` (from starter notes; verify paths directly if cloning)
