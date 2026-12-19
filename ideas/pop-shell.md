# Pop Shell

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** GNOME Shell extension (Wayland + X11); auto-tiling splits plus OS-level stacking (tabbed groups inside a tile), floating exception list, and interactive window-management mode (`Super+Return`).
- **Language / config / size:** TypeScript/JavaScript (GJS) for GNOME Shell; exact SLOC not verified via search.
- **License & status:** GPL-3.0; System76 has shifted core development to COSMIC (`cosmic-comp`), leaving Pop Shell in community-led maintenance mode.
- **Foundation / base:** GNOME Shell / Mutter (not a standalone compositor).
- **Repository:** https://github.com/pop-os/shell
- **Scope:** Auto-tiling layer for GNOME Shell that served as the workflow predecessor to `cosmic-comp`'s native tiling engine.

## Ideas worth taking

- **Modal window-management mode (`Super+Return`) for resize/swap/move.** `adopt` (related chord model already in `tam-pane 0.8.42` via the one-handed chord composer/overlay).
  - Grouping resize, move, and swap actions under a dedicated temporary mode keeps normal keybindings uncluttered and easy to discover.
- **Stacking (tabbed) windows inside a single tiled slot (`Super+S`).** `consider`.
  - Same idea carried forward into `cosmic-comp`; useful if multiple windows need to share one slot without splitting further, though it adds tab-header rendering work.
- **Explicit floating-window exception list.** `adopt` (already covered by `tam-pane 0.8.42` Lua config/rules and floating scratchpad).
  - Keeping a simple, editable exception list prevents dialogs and utilities from being awkwardly forced into tiles.

## Things to avoid

- **Layering tiling onto GNOME Shell.** Pop Shell's own shift to `cosmic-comp` and GNOME-version breakage underscore why System76 itself moved tiling into a native Wayland compositor. `tam-pane` already owns its compositor on `libtam`.

## Where to look

- https://github.com/pop-os/shell (exact internal file paths not verified; predecessor to https://github.com/pop-os/cosmic-comp)
