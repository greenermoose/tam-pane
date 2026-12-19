# newm-atha

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; scrolling / zooming 2D grid ("wall" / Zoomable User Interface) with non-overlapping grid cells (e.g., 1x1, 1x2, 2x1).
- **Language / config / size:** Python (with C bindings in `pywm-atha`). Configured via Python (`~/.config/newm/config.py`) with hot reload. Exact LOC/size not confirmed from search results.
- **License & status:** MIT License. Maintained-fork attempt of `newm` (exact recent commit activity not confirmed).
- **Foundation / base:** `pywm-atha` (fork of `pywm`) wrapping `wlroots`.
- **Repository:** https://git.sr.ht/~atha/newm-atha (companion: https://git.sr.ht/~atha/pywm-atha)
- **Scope:** A laptop- and touchpad-centric scrollable, zooming 2D-wall Wayland compositor splitting low-level wlroots handling into `pywm-atha` and high-level layout/config/gesture logic into Python.

## Ideas worth taking

- **Overview mode showing all windows at once.** `consider`
  - Zooming out to show the whole workspace grid helps spatial orientation on laptops. In `tam-pane 0.8.42`, this would be an optional view transform or overlay driven behind the narrow effects interface, without drawing continuous frames when idle.
- **Touchpad gesture mappings for navigation.** `consider`
  - Direct 3-finger pan and 4-finger pinch/swipe gestures map well to `tam-pane`'s `scroller` layout and direct `libinput` stack, provided gesture handling stays small and optional.
- **Live config hot reload.** `adopt` (already in `tam-pane 0.8.42`)
  - `newm-atha` reloads `config.py` on the fly; `tam-pane` already supports live reload for its sandboxed Lua 5.5 configuration.

## Things to avoid

- **Python runtime inside the compositor loop.** Embedding Python for layout, animations, and compositor state adds heavy runtime dependencies, GC pauses, and unbounded scripting risk. `tam-pane` keeps core layout in pure C17 and sandboxes Lua 5.5 with instruction, wall-clock, and memory caps.
- **wlroots + XWayland backend (`pywm-atha`).** `tam-pane` runs its own Wayland server on `libtam` + Mesa + direct `libinput` with no wlroots or XWayland.
- **Unrestricted executable config (`config.py`).** Executing arbitrary Python on reload lacks `tam-pane`'s non-blocking, bounded Lua 5.5 sandbox.
- **Continuous zooming animation / always-scaled view rendering.** Keeping scaled surfaces redrawing continuously conflicts with `tam-pane`'s energy-first rule (idle desktop draws no frames).

## Where to look

- https://git.sr.ht/~atha/newm-atha
- https://git.sr.ht/~atha/pywm-atha
- Upstream ancestor reference: `newm` (Python `Layout` class and `~/.config/newm/config.py` design)
