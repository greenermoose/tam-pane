# fensterchef

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** X11, manual keyboard-centric tiling (ratpoison-inspired).
- **Language, config & size:** C99; custom simple configuration language; codebase size not verified.
- **License & status:** MIT; no longer actively maintained (personal project).
- **Foundation/base:** X11, Xrandr (>= 1.2), Xcursor, Xft.
- **Repository:** `https://github.com/DevByProxy/fensterchef`
- **Scope:** Standalone X11 manual tiling window manager.

## Ideas worth taking

- **Keyboard-first, ratpoison-inspired ergonomics.** `adopt` — aligns with `tam-pane 0.8.42`'s chord composer and direct keyboard control over all 4 layouts and 9 tags.
- **Clean C discipline and minimal build prerequisites.** `adopt` — matches `tam-pane 0.8.42`'s C17 + plain Make approach.
- **Custom configuration DSL.** `reject` — `tam-pane 0.8.42` uses sandboxed Lua 5.5 rather than maintaining a bespoke config grammar.

## Things to avoid

- **Manual-only frame splitting.** Requires constant user micromanagement compared to `tam-pane`'s dynamic layouts (`dwindle`, `master`, `scroller`, `monocle`).
- **Unmaintained X11/Xft dependencies.** Not relevant to Wayland / `libtam` + Mesa.

## Where to look

- `https://github.com/DevByProxy/fensterchef` — README and configuration language overview.
