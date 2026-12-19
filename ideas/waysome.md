# Waysome

*Starter notes from known design, CSV metadata, and repository summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** Wayland; programmable tiling-WM framework.
- **Language / config / size:** C with scripted API; size not measured.
- **License & status:** LGPL-2.1-or-later; historical (2014), never reached usable daily-driver state (per CSV).
- **Foundation / base:** Own Wayland implementation.
- **Repository:** `https://github.com/waysome/waysome`
- **Scope:** Ambitious early Wayland framework intended to expose compositor primitives so user scripts define all window-management behavior.

## Ideas worth taking

- **Explicit command/event IPC for external scripting.** `adopt` (already in `tam-pane 0.8.42` via line-based `tam-pane msg` IPC and sandboxed Lua 5.5, keeping core layout rules inside compiled C17).
- **Framework-before-WM architecture.** `reject` Building a blank slate where users must script basic behavior never produced a usable compositor; ship opinionated working defaults (`dwindle`/`master`/`scroller`/`monocle`) first.

## Things to avoid

- **Over-generalized "blank canvas" WM frameworks.** Trying to make every policy externally scripted before locking down a working core risks never shipping and inflates API surface and bugs.

## Where to look

- `https://github.com/waysome/waysome` (historical repository).
