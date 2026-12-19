# kiwmi

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, programmable (no built-in tiling layout; modal window management and tiling are entirely scripted in Lua).
- **Language, config & size:** C core with Lua / LuaJIT scripting (built with Meson/Ninja; also uses `pixman`). Exact line count not confirmed via web search.
- **License & status:** MPL-2.0; experimental / slow-moving (historically lagged behind newer `wlroots` releases such as 0.15).
- **Foundation/base:** `wlroots`.
- **Repository:** `https://github.com/buffet/kiwmi`
- **Scope:** Minimal compositor mechanism that exposes window-management internals to Lua/LuaJIT scripts, accompanied by `kiwmic` to evaluate Lua expressions against the running compositor over IPC.

## Ideas worth taking

- **Mechanism/policy split with Lua scripting.** `adopt` *(partially adopted in `tam-pane 0.8.42`: core C keeps 4 fast pure layouts, while Lua 5.5 handles config, dispatchers, hooks, and live reload)*.
  - Exposing clean events, focus, geometry, and binding primitives to Lua keeps compositor C code small and adaptable.
- **Runtime inspection CLI (`kiwmic`).** `consider` *(already covered cleanly by `tam-pane msg` without evaluating arbitrary remote Lua strings)*.
  - Querying focused window IDs and compositor state from the command line is essential for scripting and debugging.

## Things to avoid

- **No built-in layouts (making users script tiling from scratch).** Steep learning curve and fragile startup if a script errors. `tam-pane` ships pure C implementations of `dwindle`, `master`, `scroller`, and `monocle` so the desktop is immediately usable even on a minimal config.
- **Unsandboxed Lua/LuaJIT & remote Lua eval via IPC.** Without an instruction budget, wall-clock deadline, memory cap, and non-blocking API restrictions, user scripts can hang or crash the compositor. `tam-pane` uses sandboxed Lua 5.5 with strict limits and a line-based IPC grammar (`tam-pane msg`).
- **Aging `wlroots` pin and `pixman` dependency.** `tam-pane` uses its own Wayland server on `libtam` + Mesa + direct `libinput` with no `wlroots` or `pixman`.

## Where to look

- `https://github.com/buffet/kiwmi` (README, Lua API documentation, `kiwmic` usage)
