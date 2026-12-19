# meow

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** X11, dynamic minimal tiling (inspired by i3, Fluorite, dwm, and ragnar).
- **Language, config & size:** C; `config.h` plus Xresources (per CSV metadata); small codebase, exact size not verified.
- **License & status:** GPL-3.0; public repository, current maintenance status not verified.
- **Foundation/base:** X11 (Xlib uncertain).
- **Repository:** `https://github.com/wdkaza/meow`
- **Scope:** Standalone minimal X11 tiling window manager.

## Ideas worth taking

- **Synthesizing small best-of ideas from dwm/i3/ragnar into a minimal C core.** `adopt` — matches the exact philosophy of `tam-pane 0.8.42` and this `ideas/` folder.
- **Runtime theming separate from compiled code (Xresources analogue).** `adopt` — already handled cleanly in `tam-pane 0.8.42` via sandboxed Lua 5.5 without compile-time edits.

## Things to avoid

- **Split configuration (`config.h` recompile + Xresources).** Two mechanisms make behavior harder to trace; `tam-pane` keeps config in sandboxed Lua 5.5 and runtime commands in `tam-pane msg`.
- **GPL-3.0 code borrowing.** Read for ideas only; do not copy code unless license compatibility is approved.
- **X11/Xlib assumptions.** Not applicable to `tam-pane`'s Wayland / `libtam` stack.

## Where to look

- `https://github.com/wdkaza/meow` — README and minimal C architecture overview.
