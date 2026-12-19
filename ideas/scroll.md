# scroll

*Notes from source: https://github.com/dawsers/scroll, read at commit `d4f68c3` (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, single scrolling layout (PaperWM / niri / hyprscroller-style) with optional Sway-style `split h|v` containers inside the scrolling strip and an infinite panning canvas for floating windows.
- **Language, config & size:** C with Sway-compatible text config plus embedded Lua (`>= 5.4`, `meson.build:84`); ~80,797 lines of C/H across `sway/`, `include/`, `common/`, `swaymsg/`, `swaybar/`, and `swaynag/` (excluding the vendored `subprojects/wlroots`).
- **License & status:** MIT (`LICENSE`, Drew DeVault 2016–2017, inherited from Sway); active.
- **Foundation / base:** Sway fork with a statically linked modified `wlroots` under `subprojects/wlroots`, Meson build, `json-c`, `pcre2`, `cairo`/`pango`, and XWayland.
- **Repository:** https://github.com/dawsers/scroll
- **Scope:** A Sway drop-in replacement focused on a single customizable scrolling layout with animations, rounded decorations/shadows/blur, overview and jump modes, virtual outputs, saved spaces, trails, and a live Lua REPL (`scrollmsg --lua_repl`).

## Ideas worth taking

- **Named layout snapshots ("spaces").** `consider` *(not in `tam-pane 0.8.42`)*.
  - Saves a set of existing windows along with their container tree, fractions, and floating positions under a name so the layout can be recalled later on the same or another workspace, while tracking unmaps cleanly via `wl_listener`.
  - Source: `sway/tree/space.c` (494 lines).
- **Virtual outputs for splitting ultrawide displays.** `consider` *(not in `tam-pane 0.8.42`; compare against `tam-pane`'s Set/Mirror/Omarchy multi-display modes)*.
  - Lets a single physical monitor be split into named logical sub-outputs (`virtual_output <name> split ...`) with independent `layout_type` (horizontal/vertical) and toggle-maximize.
  - Source: `sway/commands/virtual_output.c` (262 lines).
- **Deferred Lua event queue with reference-counted nodes.** `consider` *(evaluate against `tam-pane`'s event dispatch)*.
  - `queue_event()` takes a node reference (`node_ref`) when queuing events like `view_map` or `workspace_focus`, then flushes them via an `eventfd` source (`handle_flush`) before committing transactions so destroyed windows cannot dangle during callbacks.
  - Source: `sway/lua.c:2340-2425`.
- **Workspace-wide jump labels with criteria filter.** `consider` *(after 0.8.42; also noted in `mangowm.md` and `umbriel.md`)*.
  - `jump` supports targeting workspaces, all/tiling/floating windows, trailmarks, or arbitrary `criteria` matches, with configurable jump-label keys and scale.
  - Source: `sway/commands/jump.c` (208 lines).
- **Interactive overview and continuous workspace scaling.** `consider` *(after 0.8.42)*.
  - `scale_workspace` zooms a workspace smoothly between `0.2` and `1.0` or toggles overview mode so windows remain interactive while zoomed out.
  - Source: `sway/commands/overview.c` (140 lines).
- **Live Lua evaluation over IPC (`--lua_repl`).** `consider` *(only under `tam-pane`'s existing watchdog, memory cap, and non-blocking API)*.
  - `lua_eval()` attempts `return <code>` first for REPL convenience before falling back to statement parsing, capturing stdout with `open_memstream`. Useful for debugging if restricted to `tam-pane`'s sandboxed Lua 5.5 state and line-based IPC.
  - Source: `sway/lua.c:2432-2490`, `swaymsg/main.c:933-976`.
- **Separate animation primitives (`bezier`, `spring`, `decay`, `clock`).** `consider` *(behind `tam-pane`'s narrow effects interface)*.
  - Cleanly splits curve math and clock management into small single-purpose files (`sway/animation/clock.c` 91 lines, `decay.c` 69 lines, `group.c` 67 lines, `spring.c` 143 lines), totaling 1,682 lines including `sway/desktop/animate.c`.
  - Source: `sway/animation/`.

## Things to avoid

- **Unrestricted Lua stdlib and no watchdog.**
  - `sway/config.c:326,340` calls `luaL_newstate()` and full `luaL_openlibs(config->lua.state)` with no `lua_sethook` instruction limit, wall-clock deadline, or memory cap; `lua_eval()` runs raw `lua_pcall`. A blocking call or runaway loop hangs the compositor. `tam-pane` keeps Lua 5.5 sandboxed with instruction budget, deadline, memory cap, and non-blocking calls only.
- **Monolithic layout file.**
  - `sway/tree/layout.c` is 5,836 lines and mixes scrolling placement, overview state, trails/trailmarks, alignment, and focus logic, reading global `config->` and `root->` directly. Violates `tam-pane`'s zero-global-state, pure layout, `<= ~800`-line module discipline.
- **Vendoring a forked wlroots tree and heavy inherited dependencies.**
  - Shipping a modified `subprojects/wlroots` statically linked alongside Sway's `json-c`, `pcre2`, `cairo`, `pango`, and XWayland locks maintenance to upstream churn. `tam-pane` stays on `libtam` + Mesa + direct `libinput` with no wlroots, pixman, xkbcommon, or XWayland.
- **Sway/i3 text config syntax alongside Lua.**
  - Carrying two configuration systems (text DSL plus Lua) duplicates command semantics and doubles surface area; `tam-pane` uses embedded Lua 5.5 alone.
- **Single-layout commitment.**
  - Supporting only scrolling (even with `fitfraction`/`fitsplit` emulating splits) drops native dwindle, master, and monocle modes that `tam-pane` remembers per tag.

## Where to look

- `sway/lua.c` (event queue, callback dispatch, `lua_eval`)
- `sway/config.c` (lines 326–343, Lua initialization)
- `sway/tree/layout.c` (scrolling layout, trails, overview state)
- `sway/tree/space.c` (named layout snapshot save/restore)
- `sway/commands/jump.c` (jump-label command and criteria mode)
- `sway/commands/overview.c` (workspace scaling and overview toggle)
- `sway/commands/virtual_output.c` (virtual monitor splitting)
- `sway/animation/` (`bezier.c`, `clock.c`, `decay.c`, `group.c`, `manager.c`, `spring.c`, `variable.c`)
- `sway/ipc-server.c` and `swaymsg/main.c` (`--lua_repl` wiring)
