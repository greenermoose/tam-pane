# river

*Notes from source: https://codeberg.org/river/river, read at commit `2ea74a2` (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; non-monolithic compositor that delegates all window management policy (tiling, layout, focus, bindings, decorations) to a separate client over `river-window-management-v1`. *(The old built-in dynamic tiler moved to `river-classic`.)*
- **Language, config & size:** Zig (requires Zig 0.17.1 per `README.md`); executable `$XDG_CONFIG_HOME/river/init` script (now normally starts the external WM and companions); about 15,800 lines in `river/`, 340 in `common/`, and 5,500 lines of XML in `protocol/`.
- **License & status:** GPL-3.0-only for source, MIT for protocols, CC-BY-SA-4.0 for logo/docs (REUSE-compliant; `README.md`); active.
- **Foundation / base:** `wlroots` 0.20, `xkbcommon` (>= 1.12), `libevdev`, `pixman`, optional Xwayland (`-Dxwayland` in `build.zig`).
- **Repository:** `https://codeberg.org/river/river`
- **Scope:** frame-perfect compositor/WM split via stable custom Wayland protocols; **note:** `README.md` states a strict No LLM / No AI policy for contributions to river.

## Ideas worth taking

- **Tags as 32-bit masks, also used for "focused" and "occupied" in status protocols.** `adopt` *(P3, `ext-workspace` mapping — verdict retained from starter notes)*.
  - Note from source: `river` itself no longer owns tags in the compositor; its current `river-workspace-v1` protocol lets an external WM define workspace groups and workspaces, which `river` exposes to bars via `ext-workspace-v1`.
  - Source: `protocol/river-workspace-v1.xml`, `river/WorkspaceManager.zig`.
- **Double-buffered `manage` / `render` phase separation.** `consider` *(clean mental model for frame-perfect commits inside `tam-pane`)*.
  - Separates state affecting client communication (dimensions, fullscreen, focus, bindings) in a `manage` phase from pure visual placement/order/borders in a `render` phase, waiting for client acks in between so multi-window transitions commit atomically.
  - Source: `ARCHITECTURE.md`, `protocol/river-window-management-v1.xml`, `river/WindowManager.zig`.
- **Layouts outside the compositor.** `consider` *(after P2; updated from starter `river-layout-v3.xml` note)*.
  - River pushed this all the way to an external WM via `river-window-management-v1` (version 7). In `tam-pane`, budgeted in-process Lua layouts aim for policy flexibility without a second Wayland client or IPC round-trip per frame.
  - Source: `protocol/river-window-management-v1.xml`, `river/WindowManager.zig`.
- **Configuration as an executable `init` script.** `consider` *(updated context: now spawns the WM rather than driving `riverctl`)*.
  - Starting `$XDG_CONFIG_HOME/river/init` keeps compositor startup minimal and avoids coupling configuration syntax to core code. `tam-pane` achieves a similarly small boundary through Lua 5.5 + `tam-pane msg`.
  - Source: `README.md`.
- **Unresponsive-WM timeout handling.** `consider` *(good safety analogy for external IPC/shell helpers)*.
  - `WindowManager.zig` keeps an event-loop timer (`timeout`) and defines an `unresponsive` protocol error plus `unavailable` handling for a second WM client so a wedged policy client cannot hang the compositor permanently.
  - Source: `river/WindowManager.zig`, `protocol/river-window-management-v1.xml`.

## Things to avoid

- **A custom protocol for every extension.** River now ships nine `river-*-v1.xml` protocols (window management, workspace, layer shell, input, libinput config, touch gestures, virtual keyboard, xkb bindings, xkb config). `tam-pane` prefers standard `ext-*` and `wlr-*` protocols that bars already speak.
- **Splitting core WM policy into a separate process.** Works well when users want arbitrary GC'd WMs, but adds a full state-machine round-trip (`manage_start`/`manage_finish`, inflight configures, `render_start`/`render_finish`) and protocol maintenance. `tam-pane` keeps layout pure and in-process with budgeted Lua.
- **Dependencies `tam-pane` omits.** `wlroots` 0.20, `xkbcommon`, `pixman`, and optional Xwayland; `tam-pane` runs directly on `libtam` + Mesa + `libinput`.
- **Global `server` reference.** `river/WindowManager.zig` imports `const server = &@import("main.zig").server;`; `tam-pane` maintains zero global state.

## Where to look

- `ARCHITECTURE.md` (high-level state machine overview)
- `protocol/river-window-management-v1.xml` (manage/render double-buffered protocol)
- `protocol/river-workspace-v1.xml` (external WM to `ext-workspace-v1` bridge)
- `river/WindowManager.zig` (state machine, `dirty`/`dirty_lazy`, timeout handling)
- `build.zig` (build options and optional Xwayland)
