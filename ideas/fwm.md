# fwm

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Both (Wayland primary; legacy unsupported X11 branch per CSV metadata); hybrid BSP tiling, floating, and a Box2D **physics** desktop mode.
- **Language / config / size:** C; single unified TOML configuration file plus live IPC (`fwmctl`, event streaming); exact line count not checked via web search.
- **License & status:** GPL-2.0; active.
- **Foundation / base:** `wlroots` + Box2D (physics engine).
- **Repository:** https://github.com/iluaii/fwm
- **Scope:** Feature-complete, batteries-included Wayland compositor written in C with built-in shell components (launcher, screenshot tool, audio mixer, audio visualizer, wallpaper picker, keybind cheat-sheet), session restore, event-streaming IPC, and optional Box2D physics windows.

## Ideas worth taking

- **Live IPC with event streaming (`fwmctl`).** `adopt` (already in `tam-pane 0.8.42` via `tam-pane msg`).
  - Adjusting settings live without restarting or editing config files — plus streaming events for scripts and `tam-dock` — matches `tam-pane`'s line-based Unix-socket IPC direction.
- **Built-in session restore.** `consider`.
  - Recording workspace/tag placement and window layouts so applications come back in familiar spots across restarts is genuinely useful — provided it stays small, explicit, and non-blocking (not hiding bugs behind opaque state dumps).
- **Built-in keybind cheat-sheet concept.** `adopt` (already in `tam-pane 0.8.42` via chord composer/overlay).
  - Discovering bindings quickly directly from live compositor state pairs naturally with `tam-pane`'s one-handed chord composer/overlay (with full visual UI remaining in `tam-dock` where appropriate).

## Things to avoid

- **Box2D physics engine inside the compositor.** Continuous rigid-body simulation (mass, velocity, gravity, collisions, bouncing windows) burns CPU/GPU frames continuously — directly opposite to `tam-pane`'s energy-first design ("idle desktop draws no frames").
- **Monolithic built-in desktop shell (launcher, audio mixer, audio visualizer, wallpaper picker, screenshot tool).** Pulling an entire desktop environment into the compositor process balloons code size, coupling, and failure blast radius. `tam-pane` keeps bar, menu, and panels in `tam-dock` (D287).
- **`wlroots` dependency.** Conflicts with `tam-pane`'s own Wayland server on `libtam` + Mesa + direct `libinput`.

## Where to look

- Repository: https://github.com/iluaii/fwm
- Companion CLI cited in README: `fwmctl`
