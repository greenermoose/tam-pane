# TideWM

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; hybrid with three live-switchable layout engines: **Classic** (BSP, master/stack, or cascade tiling with numbered workspaces), **Scroll** (infinite strip of columns per output), and **Ocean** (endless 2D canvas with panning/zooming camera and window groups called "reefs").
- **Language / config / size:** Rust; custom readable `.wave` config language ("Wave", described as `key = value` style with Lua-like/expressive scaling; README/search mentions both Wave config and Lua—verify exact boundary in repo) with instant hot reload on save. Exact LOC/size not confirmed from search results.
- **License & status:** Core code and bundled Wave config engine under **GPL-3.0-or-later**; packaged logo CC BY-SA 4.0 (4K variant CC BY-NC-SA 4.0); bundled fonts OFL-1.1. Recent commit cadence not confirmed beyond active GitHub repo.
- **Foundation / base:** Smithay; init-agnostic (`libseat`, no systemd required).
- **Repository:** https://github.com/Fi3w0/TideWM
- **Scope:** A modular, water-themed Wayland compositor combining three live-switchable layout paradigms, `tidectl` IPC/diagnostics, event streaming, and optional shader-driven water effects.

## Ideas worth taking

- **Live layout switching without closing windows.** `adopt` (already in `tam-pane 0.8.42` across `dwindle`, `master`, `scroller`, `monocle` per tag)
  - Reinforces keeping window identity and state independent of the active layout algorithm.
- **Event-streaming IPC (`tidectl subscribe`) so bars never poll.** `consider`
  - Streaming window, tag, and focus change events over `tam-pane msg` (or an event subscription line mode) lets `tam-dock` stay completely event-driven and idle when nothing changes—directly supporting Tamlinux's energy-first design.
- **Built-in health/performance diagnostics (`tidectl perf`, `tidectl doctor`).** `consider`
  - Small read-only IPC queries exposing frame draw count, idle time, active output state, and Lua budget stats make debugging power wakeups and regressions far easier than log scraping.
- **Init-system independence via `libseat`.** `adopt` (aligns with `libtam` design)
  - Avoid hardcoding systemd assumptions in the compositor core.
- **Instant reload on config save.** `adopt` (already in `tam-pane 0.8.42` via Lua 5.5 live reload)

## Things to avoid

- **Inventing a bespoke config language (`.wave`).** Creates parser maintenance, editor tooling gaps, and documentation overhead. `tam-pane` uses standard, embedded Lua 5.5 with strict sandbox limits.
- **Theme-heavy shader effects (ripples, swaying dragged windows, wave transitions, frosted glass) and bundled 4K wallpapers.** Decorative shaders complicate rendering and encourage continuous redraws; keep `tam-pane` energy-first with effects strictly narrow and optional, and leave wallpaper/branding outside the compositor core.
- **Endless 2D panning/zooming canvas ("Ocean") as a default paradigm.** Adds camera state, hit-testing, and coordinate transform complexity beyond `tam-pane`'s 4 clean layouts + floating scratchpad.
- **Rust / Smithay stack.** Incompatible with `tam-pane`'s C17 + plain Make + `libtam` architecture.

## Where to look

- https://github.com/Fi3w0/TideWM (README, `tidectl` commands, and Wave config docs)
