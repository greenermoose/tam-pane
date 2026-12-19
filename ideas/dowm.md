# doWM

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11, hybrid (user-defined static tiling layouts keyed by active window count, plus floating mode).
- **Language / config / size:** Go; YAML config (`~/.config/doWM/doWM.yml`) with `autostart.sh` and error-guarded `auto-reload`; exact line count not checked via web search.
- **License & status:** MIT License; active.
- **Foundation / base:** X11 via Go X binding (per CSV metadata; specific Go package not checked in source).
- **Repository:** https://github.com/BobdaProgrammer/doWM
- **Scope:** Lightweight Go X11 window manager offering 10 workspaces, multi-monitor focus/drag, custom per-window-count tiling templates, gaps, resize increments, and hot-reloadable YAML configuration.

## Ideas worth taking

- **Count-indexed custom tiling templates (1..N windows).** `consider`.
  - Defining exact geometric layouts per active window count (`1` through `N`) makes small-count workspaces deterministic and easy to tune without inventing a new algorithm for every arrangement. On `tam-pane`, a pure declarative slot table could be tested as a Lua helper or layout idea if ever needed.
- **Error-guarded hot reload (`auto-reload`).** `adopt` (already good practice for `tam-pane`'s live Lua reload).
  - Keeping the previous valid configuration live when a reloaded file contains syntax or validation errors prevents breaking a running desktop session.
- **Separate outer and inner tiling gaps.** `consider`.
  - Exposing independent outer edge gaps vs interior window gaps is a small, clean config option.

## Things to avoid

- **Go garbage-collected runtime as a compositor core.** Go's GC pauses and larger binary/runtime footprint conflict with `tam-pane`'s C17, plain Make, low-latency, energy-first compositor design.
- **YAML configuration + separate `autostart.sh`.** YAML's indentation/typing quirks and unbounded shell autostart scripts are weaker than `tam-pane`'s budgeted, non-blocking Lua 5.5 configuration.
- **X11-only architecture relying on `picom` for effects.** `tam-pane` is Wayland-only on `libtam` + Mesa with effects behind a narrow interface.

## Where to look

- Repository: https://github.com/BobdaProgrammer/doWM
- Config files cited in search results: `~/.config/doWM/doWM.yml`, `autostart.sh`
