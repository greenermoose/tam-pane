# Snapwm

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic tiling window manager.
- **Language / config / size:** C; reloadable plain-text rc configuration.
- **License & status:** No standalone `LICENSE` file in repository root (README points to `snapwm.c` header; likely MIT/X-style lineage from `catwm`/`dwm`, unverified); dormant (per CSV; ArchWiki lists Active).
- **Foundation / base:** Built on `dminiwm` (same author, `moetunes`), using Xlib, adding a built-in bar and reloadable rc file.
- **Repository:** <https://github.com/moetunes/snapwm-stable>
- **Scope:** Small `dwm`-lineage tiling WM with integrated bar and runtime config reload.

## Ideas worth taking

- **Reloadable configuration without restarting the WM.** `adopt` (aligns with `tam-pane 0.8.42`'s Lua 5.5 config and `tam-pane msg` IPC). Preserving open windows and layout state across config reloads is essential for daily use.
- **Single-source lineage simplification.** `consider` as a cautionary reference: adding reloadable config on top of a tiny base (`dminiwm`) shows how quickly a minimal C WM grows once real usability features land.

## Things to avoid

- **Built-in status bar.** `tam-pane` keeps bar chrome in separate `tam-dock` rather than inside the compositor.
- **Unclear/missing standalone license file.** Do not copy code from repositories without an explicit verified license header or file.
- **Custom text rc parser.** `tam-pane` already delegates configuration parsing and logic to sandboxed Lua 5.5.

## Where to look

- <https://github.com/moetunes/snapwm-stable>
