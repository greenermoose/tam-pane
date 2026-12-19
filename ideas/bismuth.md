# Bismuth

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** Borderline — KDE KWin add-on providing i3/dwm-like automatic tiling inside KWin (Plasma 5 only).
- **Language, config & size:** TypeScript (with QML/JavaScript for KWin APIs); codebase size not verified.
- **License & status:** MIT; archived on 2024-06-16 (read-only), superseded by Plasma 5.27+/6 native tiling.
- **Foundation/base:** KWin scripting API (not a standalone compositor/WM).
- **Repository:** `https://github.com/Bismuth-Forge/bismuth`
- **Scope:** Third-party tiling extension layered on top of KDE Plasma's window manager.

## Ideas worth taking

- **Familiar dwm/i3-like automatic tiling ergonomics for users coming from full DEs.** `adopt` — already addressed in `tam-pane 0.8.42` with 4 built-in layouts (`dwindle`, `master`, `scroller`, `monocle`) and floating scratchpad.
- **First-class tiling owned by the compositor itself.** `adopt` — Bismuth's archival after KWin added native tiling shows why tiling belongs natively in `tam-pane` rather than as an external plugin layer.

## Things to avoid

- **Bolting tiling onto a separate stacking WM via scripting APIs.** Fragile across upstream upgrades (the exact reason Bismuth ended at Plasma 5).
- **TypeScript/QML/KDE runtime stack.** Completely outside `tam-pane`'s C17, plain Make, `libtam` + Mesa + direct `libinput` footprint.

## Where to look

- `https://github.com/Bismuth-Forge/bismuth` — archived README and archival rationale.
