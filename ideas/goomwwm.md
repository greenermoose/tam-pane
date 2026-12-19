# goomwwm

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** X11, hybrid minimal floating WM with keyboard-driven snapping/pseudo-tiling and tagging (borderline tiler, inspired by musca).
- **Language, config & size:** C (cleanroom implementation); compile-time/source configuration (details uncertain); small codebase, exact size not verified.
- **License & status:** MIT/X11; maintenance status not verified.
- **Foundation/base:** X11 (Xlib uncertain), Xinerama-aware, EWMH-compliant.
- **Repository:** `https://github.com/seanpringle/goomwwm`
- **Scope:** Standalone lightweight floating/pseudo-tiling X11 window manager.

## Ideas worth taking

- **Fast keyboard-driven floating placement and tagging.** `consider` — `tam-pane 0.8.42` already provides floating scratchpad and 9 tags; lightweight keyboard snap actions for floating windows could be a small, clean addition if ever wanted.
- **Cleanroom minimal C ethos.** `adopt` — matches `tam-pane 0.8.42`'s small, zero-global-state C17 module style.
- **Floating-first without real automatic layouts.** `reject` — `tam-pane` is tiling-first with 4 built-in layouts (`dwindle`, `master`, `scroller`, `monocle`).

## Things to avoid

- **Compile-time-only hotkeys and geometry rules.** `tam-pane` handles runtime config via sandboxed Lua 5.5 and live control via `tam-pane msg`.
- **Xinerama/EWMH-era multi-monitor assumptions.** Wayland outputs and direct `libinput` handle geometry and scaling cleanly without X11 quirks.

## Where to look

- `https://github.com/seanpringle/goomwwm` — README and keyboard-action design.
