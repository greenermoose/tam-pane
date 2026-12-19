# QuickTile

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** Borderline — hotkey snap-to-grid utility layered over an existing X11 WM (WinSplit Revolution style); does not own focus or stacking.
- **Language, config & size:** Python 3; small utility, exact config format and size not verified.
- **License & status:** GPL-2.0-or-later; maintained selectively as a hobby project.
- **Foundation/base:** X11/EWMH properties on top of an external window manager.
- **Repository:** `https://github.com/ssokolow/quicktile`
- **Scope:** Standalone X11 window-snapping hotkey daemon, not a window manager.

## Ideas worth taking

- **Cycling preset fractions (e.g., 1/2, 1/3, 2/3) on repeated keypress.** `consider` — lightweight ergonomic idea for floating windows or column width cycling in `tam-pane 0.8.42`'s `scroller` layout (already achievable via Lua 5.5 + `tam-pane msg` without core bloat).
- **External daemon fighting another WM for geometry.** `reject` — `tam-pane 0.8.42` owns layout, focus, stacking, and keybinds in one cohesive compositor.

## Things to avoid

- **Python runtime daemon for window geometry.** Adds memory overhead, startup latency, and wakeups against energy-first idle.
- **Split authority over focus and stacking.** Causes races and inconsistent state that disappear when the compositor owns tiling directly.

## Where to look

- `https://github.com/ssokolow/quicktile` — README and grid-cycling keybinding concept.
