# shod

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; mouse-driven hybrid floating + tiling + tabbed WM — windows are tiled and tabbed inside **floating containers** via titlebar/border drag-and-drop.
- **Language / config / size:** C; config format unverified.
- **License & status:** MIT License (small utility files like colorspace `color.c` noted as public domain); GitHub repo `phillbush/shod` is **archived**, development moved to Codeberg (`seninha/shod`).
- **Foundation / base:** Standalone X11 window manager.
- **Repository:** <https://codeberg.org/seninha/shod> (archived mirror: <https://github.com/phillbush/shod>)
- **Scope:** Distinctive hybrid container WM bridging floating desktops and drag-and-drop tiling/tabbing.

## Ideas worth taking

- **Drag-to-tab / drag-to-tile affordances for pointer users.** `consider` (low priority). While `tam-pane 0.8.42` is keyboard-first, clean pointer interactions for reordering tiled windows or moving into the floating scratchpad make mixed laptop/trackpad use smoother.
- **Clean MIT/C minimalism.** Good source to inspect if pointer-driven container splitting ever becomes a goal.

## Things to avoid

- **Arbitrary nested tiling+tabbing inside floating containers.** Adds substantial geometry, focus-routing, hit-testing, and decoration complexity — far beyond `tam-pane`'s crisp 4-layout model (`dwindle`/`master`/`scroller`/`monocle`) + floating scratchpad.
- **Mouse-only primary workflow.** Contradicts `tam-pane`'s keyboard-first chord composer ethos.
- **Reliance on archived mirror URLs.** Follow the Codeberg upstream if checking source later.

## Where to look

- <https://codeberg.org/seninha/shod> (current upstream)
- <https://github.com/phillbush/shod> (archived read-only mirror)
