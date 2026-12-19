# hwm

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** X11, scrolling-column tiling (niri's layout model with dwm's construction, no built-in bars).
- **Language, config & size:** C; `config.h` recompile; small codebase, exact size not verified.
- **License & status:** No explicit license file confirmed in public search (verify repository root before reusing anything); active hackerspace project (`hos` ecosystem by Base42 / `42dotmk`).
- **Foundation/base:** Xlib only (per CSV metadata).
- **Repository:** `https://github.com/42dotmk/hwm`
- **Scope:** Standalone minimal scrolling X11 window manager paired with separate small tools (`hterm`, `hmenu`, `hed`, `hsm`).

## Ideas worth taking

- **Niri-style scrolling columns built with dwm-level simplicity.** `adopt` — directly validates `tam-pane 0.8.42`'s `scroller` layout inside a small, plain-Make C17 codebase.
- **No built-in bar; compose with separate focused tools.** `adopt` — already in `tam-pane 0.8.42` via separate `tam-dock`.

## Things to avoid

- **Compile-time `config.h` only.** `tam-pane 0.8.42` uses sandboxed Lua 5.5 and line-based `tam-pane msg` so users do not rebuild to change layout rules or keybinds.
- **Unlicensed/unverified reuse.** Check for an explicit `LICENSE` file in `42dotmk/hwm` before reading closely or taking any code.
- **Xlib-only implementation.** Does not apply to `tam-pane`'s Wayland / `libtam` + Mesa + direct `libinput` stack.

## Where to look

- `https://github.com/42dotmk/hwm` — README and scrolling-column layout mechanics.
