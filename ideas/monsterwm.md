# monsterwm

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; minimal dynamic tiling WM (ancestor of `monsterwm-xcb` and `FrankenWM`).
- **Language / config / size:** C; compile-time `config.h` copied from `config.def.h` template.
- **License & status:** Has `LICENSE` file in repo (classified as **GPL-3.0** by Arch Linux PKGBUILDs — verify file text before any code reuse); dormant/unknown.
- **Foundation / base:** Direct Xlib (`libX11`); separate community port exists as `monsterwm-xcb`.
- **Repository:** <https://github.com/c00kiemon5ter/monsterwm>
- **Scope:** Tiny, suckless-style dynamic tiling WM with minimal runtime overhead.

## Ideas worth taking

- **Shipped default config template (`config.def.h` pattern).** `adopt` in spirit (adapted to Lua 5.5 in `tam-pane 0.8.42`): keep a clean, documented default config committed in-repo so user edits never conflict with upstream defaults.
- **Tiny, focused dynamic-tiling core.** `adopt` (already echoed by `tam-pane`'s small C17 modules and 4-layout cap).

## Things to avoid

- **Compile-time C configuration.** Recompiling to change bindings or tags is a poor fit next to `tam-pane`'s sandboxed Lua 5.5 and live `tam-pane msg` IPC.
- **GPL-3.0 code borrowing.** Treat as design reference only without explicit license approval.
- **Xlib synchronous design.** Even within its own ecosystem, `monsterwm` spurred `monsterwm-xcb` to escape Xlib's limits; irrelevant directly to `tam-pane`'s Wayland/libtam stack.

## Where to look

- <https://github.com/c00kiemon5ter/monsterwm>
- See descendant [frankenwm.md](frankenwm.md) for the expanded XCB rewrite.
