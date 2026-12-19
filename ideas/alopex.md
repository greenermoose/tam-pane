# Alopex

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; tabbed tiling window manager with a tagging system.
- **Language / config / size:** C; config format unverified.
- **License & status:** No dedicated `LICENSE` file in repo root (copyright defaults apply unless stated inside source); status unknown.
- **Foundation / base:** XCB and Cairo rendering.
- **Repository:** <https://github.com/TrilbyWhite/alopex>
- **Scope:** Lightweight tabbed + tiled X11 WM ("a tabbed tiling window manager, with fur").

## Ideas worth taking

- **Tabbed grouping within a tiled slot.** `consider`. Grouping related windows (e.g., two docs or terminals) into tabs inside one tile avoids crowding small screens. Check whether `tam-pane`'s `scroller` and `monocle` layouts already cover most of this need before adding tab-bar chrome.
- **Tag-based workspace model.** `adopt` (already in `tam-pane 0.8.42` via 9 tags with Set/Mirror/Omarchy).

## Things to avoid

- **Cairo 2D rendering dependency.** `tam-pane` renders directly with `libtam` + Mesa and avoids pulling Cairo/pixman-class 2D stacks into the compositor.
- **Ambiguous/unlicensed source.** Never copy code from repositories without a clear OSI license.
- **Tab-bar UI bloat inside every tile.** Increases chrome, hit-testing, and font rendering surface inside the compositor.

## Where to look

- <https://github.com/TrilbyWhite/alopex>
