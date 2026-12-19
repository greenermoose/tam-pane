# Wingo

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; true hybrid floating and tiling **per workspace**, themeable.
- **Language / config / size:** Go; static INI-style config plus custom expression-oriented command language (**Gribble**).
- **License & status:** WTFPL; dormant / maintenance mode.
- **Foundation / base:** Pure Go using XGB (X Go Binding); zero C/Xlib core.
- **Repository:** <https://github.com/BurntSushi/wingo>
- **Scope:** Full-featured X11 WM with Unix-socket IPC (`wingo-cmd`), composable nested commands, and per-workspace mode switching.

## Ideas worth taking

- **Composable IPC commands and Unix-socket client (`wingo-cmd`).** `adopt` (partially in `tam-pane 0.8.42` via line-based `tam-pane msg`). Clean, queryable Unix-socket IPC lets shell scripts and tools inspect state and compose actions without embedding an entire scripting ecosystem into every tool.
- **Per-workspace hybrid mode (floating vs. tiling).** `consider`. Switching behavior cleanly per tag/workspace (rather than only per-window overrides) reduces friction for media/design tags, though `tam-pane` currently handles exceptions with the floating scratchpad and layout cycling.
- **Clean separation between static defaults and dynamic command API.** `adopt` (fits `tam-pane`'s split between Lua config and `tam-pane msg` runtime control).

## Things to avoid

- **Inventing a bespoke expression language (Gribble).** Custom DSLs add parser/docs maintenance; `tam-pane` uses sandboxed Lua 5.5 specifically to avoid building a homegrown scripting language.
- **Reflection-driven command dispatch.** Relies on Go runtime reflection; C17 `tam-pane` needs explicit, typed, zero-global-state command tables.
- **Large theming surface inside the WM.** Keep rich chrome out of the compositor (`tam-dock` and minimal Mesa borders stay leaner).

## Where to look

- <https://github.com/BurntSushi/wingo>
- Gribble command language repo referenced from Wingo docs (BurntSushi/gribble)
