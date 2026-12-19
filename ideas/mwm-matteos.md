# mwm (Matteo's)

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** X11, dynamic dwm-flavoured tiling (not Motif `mwm`).
- **Language, config & size:** C; `config.h` recompile (per CSV metadata); very small suckless-style codebase, exact size not verified.
- **License & status:** No explicit license file found in public repository summary; maintenance status not verified.
- **Foundation/base:** Xlib.
- **Repository:** `https://github.com/mattmezza/mwm`
- **Scope:** Standalone tiny X11 tiling window manager with `mwmc` IPC client (per CSV metadata).

## Ideas worth taking

- **Minimal C tiling WM paired with a tiny dedicated IPC client (`mwmc`).** `adopt` — already in `tam-pane 0.8.42` as line-based `tam-pane msg`.
- **Small, readable suckless-style scope.** `adopt` — matches `tam-pane 0.8.42`'s small C17 modules and plain Make build.

## Things to avoid

- **Missing license.** Without an explicit open-source license, default copyright applies; do not copy code from this repository.
- **Compile-time-only `config.h`.** `tam-pane` uses sandboxed Lua 5.5 for runtime configuration.
- **Name collision with Motif `mwm`.** Always qualify when citing to avoid confusion.

## Where to look

- `https://github.com/mattmezza/mwm` — README and `mwmc` overview (ideas only; no explicit license found).
