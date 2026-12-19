# Compiz Grid plugin

*Starter notes from known design and CSV metadata; no verified public repository (2026-12-19).*

## What it is

- **Protocol & tiling style:** Borderline — grid/corner placement plugin for Compiz (keyboard-driven half/quarter/third snapping inside a stacking/compositing WM).
- **Language, config & size:** C/C++ plugin (exact Compiz plugin version and codebase size not verified).
- **License & status:** Unknown (no verified standalone public repository in this batch).
- **Foundation/base:** Compiz plugin API (X11).
- **Repository:** None verified.
- **Scope:** Placement plugin inside Compiz, not a standalone window manager.

## Ideas worth taking

- **Simple half/quarter/third grid placement actions.** `consider` — low-priority ergonomic option for floating windows in `tam-pane 0.8.42`, best kept in sandboxed Lua 5.5 + `tam-pane msg` rather than adding core complexity.
- **Compositor-plugin tiling model.** `reject` — `tam-pane 0.8.42` builds its 4 layouts (`dwindle`, `master`, `scroller`, `monocle`) natively rather than relying on an external plugin API.

## Things to avoid

- **Heavy Compiz-era compositing effects and plugin architecture.** Works directly against `tam-pane`'s zero-global-state C17 design and energy-first idle goal.
- **Relying on unverified historical source details.** No standalone repository was verified for this entry.

## Where to look

- Historical; no verified public repository.
