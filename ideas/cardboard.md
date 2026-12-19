# Cardboard

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, scrolling (PaperWM-inspired single horizontal scrollable row per workspace with vertically maximized windows).
- **Language, config & size:** C++ (C++17/C++20); executable script config invoking its `cutter` IPC client (similar to `swaymsg`). Exact line count not confirmed via web search.
- **License & status:** GPL-3.0-or-later; unmaintained / experimental (original high-school hackathon project, predates newer breaking `wlroots` changes).
- **Foundation/base:** `wlroots`, optional/default XWayland.
- **Repository:** `https://gitlab.com/cardboardwm/cardboard`
- **Scope:** Laptop-focused scrollable-strip compositor with per-output workspaces (each having its own horizontal strip), `libcardboard` library, and `cutter` CLI IPC tool.

## Ideas worth taking

- **Horizontal scrollable strip with off-screen overflow.** `adopt` *(already in `tam-pane`, `scroller` layout added in 0.2.5)*.
  - Keeping windows full-height on a horizontal strip prevents cramped tiling on laptop screens while preserving spatial order across outputs.
- **Executable IPC client as the configuration interface (`cutter` / `libcardboard`).** `reject` *(in favor of `tam-pane`'s embedded Lua 5.5 + line-based `tam-pane msg` IPC)*.
  - Having a separate CLI client works for external scripting, and `tam-pane msg` fills that role, while Lua 5.5 handles structured startup config and live reload without spawning a shell full of subprocess calls on startup.

## Things to avoid

- **C++17/C++20 codebase and unmaintained `wlroots` coupling.** Search notes explicitly describe a messy hackathon codebase stalled behind breaking `wlroots` updates. `tam-pane` keeps small single-purpose C17 modules on its own `libtam` Wayland server with zero global state.
- **XWayland enabled by default.** `tam-pane` omits XWayland entirely.
- **Shell-script startup calling IPC repeatedly.** Spawning one CLI process per config directive adds latency and ordering fragility compared to direct in-process Lua evaluation with a watchdog.

## Where to look

- `https://gitlab.com/cardboardwm/cardboard` (README and project description)
