# newm

*Starter notes from known design, CSV metadata, and repository summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** Wayland; scrolling / 2D grid tiling ("arbitrarily large 2D tiled wall").
- **Language / config / size:** Python for layout/config logic, C (`pywm` over `wlroots`) for rendering; size not measured.
- **License & status:** MIT; archived / unmaintained.
- **Foundation / base:** `pywm` / `wlroots`, with XWayland support.
- **Repository:** `https://github.com/jbuchermn/newm`
- **Scope:** Laptop/touchpad-first compositor arranging non-overlapping tiled windows (1×1, 1×2, 2×1, etc.) on an infinite 2D wall navigated via multi-touch gestures, with blur, panel, borders, and window swallowing.

## Ideas worth taking

- **Touchpad-first gesture navigation for scrolling layouts.** `consider` `tam-pane 0.8.42` already ships a `scroller` layout (1D strip) and direct `libinput` handling; mapping clean multi-touch swipe gestures to scroll columns/workspaces (while honoring energy-first idle) could feel great on laptops.
- **Infinite 2D tiled wall.** `reject` Extending from a 1D `scroller` strip plus 9 tags to an unbounded 2D coordinate grid complicates mental models, focus movement, tag indicators, and IPC geometry for marginal gain over `scroller` + tags.
- **Split core rendering (C) from high-level policy (script).** `adopt` (already in `tam-pane 0.8.42` with C17 core + sandboxed Lua 5.5 instead of Python).

## Things to avoid

- **Python runtime in the compositor control loop.** Python adds startup latency, GIL/GC pauses, heavier dependencies, and a broad unsandboxed attack surface compared to `tam-pane`'s sandboxed Lua 5.5.
- **Bundled panel/blur chrome & XWayland.** `tam-pane` separates the bar/dock into `tam-dock`, avoids `wlroots` and XWayland, and prioritizes energy-first idle over always-on shader blur.

## Where to look

- `https://github.com/jbuchermn/newm` (archived repository).
