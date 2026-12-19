# wmderland

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** X11, manual binary space-partitioning (BSP) tree (i3-inspired).
- **Language, config & size:** C++; plain-text config at `~/.config/wmderland/config` styled after i3/i3-gaps; exact codebase size not verified.
- **License & status:** MIT; repository public, recent maintenance status not verified.
- **Foundation/base:** Xlib.
- **Repository:** `https://github.com/aesophor/wmderland`
- **Scope:** Standalone X11 manual tiling window manager.

## Ideas worth taking

- **Explicit i3-style BSP split containers.** `reject` — `tam-pane 0.8.42` stays with its 4 dynamic layouts (`dwindle`, `master`, `scroller`, `monocle`) plus floating scratchpad; manual tree container hierarchies add state and keybinding overhead for marginal gain.
- **Readable plain-text example config.** `consider` — already addressed differently in `tam-pane 0.8.42` via sandboxed Lua 5.5, though shipping a clear minimal example that avoids a blank screen on first launch is a good sanity check.
- **Clean separation of layout tree from display calls.** `adopt` — aligns with `tam-pane 0.8.42`'s small, zero-global-state C17 modules.

## Things to avoid

- **Blank-screen failure without a pre-existing config file.** `wmderland`'s README warns users must copy an example config before launch; `tam-pane` should always boot cleanly with safe defaults.
- **C++ and i3-specific config grammar.** Adds runtime/build weight and a custom parser when `tam-pane` already embeds sandboxed Lua 5.5 and builds with C17 + plain Make.
- **Xlib dependency.** Not applicable to `tam-pane`'s Wayland / `libtam` + Mesa + direct `libinput` stack.

## Where to look

- `https://github.com/aesophor/wmderland` — README and example config.
