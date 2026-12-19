# skarwm

*Starter notes from known design and CSV metadata; no verified public repository (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11, keyboard-driven tiling and scrollable layout (per CSV metadata).
- **Language, config & size:** Odin; config mechanism and codebase size unknown.
- **License & status:** Unknown; no public repository verified.
- **Foundation/base:** X11 (exact library unknown).
- **Repository:** None verified.
- **Scope:** Standalone keyboard-driven tiling and scrolling X11 window manager with IPC.

## Ideas worth taking

- **Unified tiling + scrollable layout model with IPC.** `adopt` — already in `tam-pane 0.8.42` (`dwindle`, `master`, `scroller`, `monocle` plus line-based `tam-pane msg`).
- **Keyboard-first control surface.** `adopt` — already in `tam-pane 0.8.42` via the chord composer and sandboxed Lua 5.5 bindings.

## Things to avoid

- **Odin compiler dependency.** `tam-pane` uses C17 and plain Make.
- **Assuming unverified design details.** No public source exists to confirm implementation quality, IPC format, or licensing.

## Where to look

- Historical; no verified public repository.
