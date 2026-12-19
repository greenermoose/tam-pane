# dwm

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic tiling (`master`/`stack` and `monocle`) with bitmask tags. Ancestor of `dwl` and a large fraction of the Wayland tiling ecosystem.
- **Language, config & size:** C, very small (traditionally ~2,000 lines in `dwm.c`, plus `drw.c`/`drw.h` and `util.c`/`util.h`); configured by editing `config.h` (copied from `config.def.h`) and recompiling.
- **License & status:** MIT/X Consortium License; active (current development line `6.8`, following `6.7`).
- **Foundation / base:** Xlib (X11).
- **Repository:** `https://git.suckless.org/dwm`
- **Scope:** Suckless reference implementation of tag-based dynamic tiling, keeping a tiny static C footprint.

## Ideas worth taking

- **Tags as bitmasks.** `adopt` *(in `tam-pane`, 0.0.1; 9 tags in `tam-pane 0.8.42`)*.
  - Each client carries a bitmask (`tags`), so a window can belong to several tags and a view can show several tags simultaneously. This is the root of `tam-pane`'s tag model.
- **The previous tag set.** `adopt` *(in `tam-pane`, 0.0.1)*.
  - Two slots swapped by `view(0)`; this is `tam-pane`'s `tp_tagview_back`.
- **Master area count and factor per monitor.** `adopt` *(delivered in `tam-pane` `master` layout; in `0.8.42`, all 4 layouts are remembered per tag)*.
  - Keeps `master`/`stack` tuning fast and predictable.
- **Small, readable C core with plain Make.** `adopt` *(already in `tam-pane 0.8.42`)*.
  - `tam-pane` preserves the clarity of a small C + Make build while enforcing zero global state and splitting modules cleanly (`<= ~800` lines each).

## Things to avoid

- **Configuration only by recompiling (`config.h`).** Editing C headers and rebuilding/restarting for keybinds or colors slows iteration. `tam-pane 0.8.42` uses embedded Lua 5.5 with live reload and safety caps.
- **One monolithic source file (`dwm.c`) with file-scope globals.** Works at ~2,000 lines on Xlib, but does not scale cleanly to a full Wayland compositor; `tam-pane` enforces zero global state and small single-purpose modules (`<= ~800` lines).
- **Built-in status bar (`drw.c`).** Tamlinux keeps bar, menu, and panels in the separate `tam-dock` process (Quickshell retired under D287).

## Where to look

- `https://git.suckless.org/dwm` (`dwm.c`, `config.def.h`, `drw.c`, `util.c`, `config.mk`, `LICENSE`, `README`)
- `dwm.c` functions: `view`, `toggleview`, `tag`, `toggletag`, `tile`
