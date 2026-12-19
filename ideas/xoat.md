# xoat

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** X11, dynamic asymmetric tiling ("obstinate, asymmetric, tiling window manager for X" by musca's author).
- **Language, config & size:** C; compile-time/source-embedded configuration (details uncertain); very small codebase, exact size not verified.
- **License & status:** MIT/X11; status not verified (historical/minimal project).
- **Foundation/base:** X11 (exact library details not verified).
- **Repository:** `https://github.com/seanpringle/xoat`
- **Scope:** Standalone minimalist X11 tiling window manager.

## Ideas worth taking

- **Opinionated, minimal dynamic tiling rules.** `adopt` — echoes `tam-pane 0.8.42`'s focused set of 4 layouts (`dwindle`, `master`, `scroller`, `monocle`) with predictable placement instead of sprawling layout combinators.
- **Small single-purpose C implementation.** `adopt` — matches `tam-pane 0.8.42`'s plain Make, C17, small-module discipline.
- **Fixed asymmetric-only layout.** `reject` — too rigid as a sole mode; `tam-pane` needs `scroller`, `monocle`, `dwindle`, and `master` plus floating scratchpad.

## Things to avoid

- **Compile-time-only configuration.** Forces recompiles for routine tweaks; `tam-pane` uses sandboxed Lua 5.5 and `tam-pane msg`.
- **X11-only event assumptions.** Does not transfer directly to `libtam` + Wayland.

## Where to look

- `https://github.com/seanpringle/xoat` — README and layout logic.
