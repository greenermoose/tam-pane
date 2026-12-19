# CwC

*Notes from source: https://github.com/Cudiph/cwcwm, read at commit `3f3e5d0` (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, dynamic (master/stack, BSP, floating, tabbed containers, tags instead of workspaces).
- **Language / config / size:** C and Lua; Lua config (`~/.config/cwc/rc.lua`) with live reload plus C `dlopen` plugins. About 26,153 lines of C/H (`src/`, `include/`), 10,135 lines of Lua (`lib/`, `defconfig/`), 853 lines of plugins (`plugins/`), and 396 lines in `cwctl/`.
- **License & status:** GPL v3 (`COPYING`), with GPL v2 AwesomeWM and CC0 TinyWL notices preserved in `LICENSE.md`; active (`README.md` notes crashes may still happen).
- **Foundation / base:** wlroots 0.20, LuaJIT, LGI/Cairo/Pango, XWayland, `xkbcommon`, `hyprcursor`, `libinput`, `xxhash`.
- **Repository:** https://github.com/Cudiph/cwcwm
- **Scope:** AwesomeWM-inspired extensible Wayland compositor with signal-driven Lua configuration, hot reload, C plugins, and a companion `cwctl` IPC tool.

## Ideas worth taking

- **State-barrier live Lua reload.** `adopt` (already has live reload in `tam-pane 0.8.42`; good reference for object re-registration).
  - `src/luac.c` (`cwc_restart_lua`, `reregister_lua_object`) clears keybind maps, timers, and Lua signal handlers, closes and re-opens the Lua state across a clear old/new barrier, then walks existing C lists (`toplevels`, `containers`, `outputs`, `tags`, `devices`, `layer_shells`, `plugins`, `tablets`) to re-register them and emit signals. Doing the restart from an idle callback (`luaC_reload`) avoids tearing down the active Lua stack from inside a Lua C call.
- **Coalesced idle layout scheduling and serial-gated resize commits.** `consider`.
  - `src/desktop/transaction.c` batches output and tag relayouts onto a single `wl_event_loop_add_idle` pass (`transaction_schedule_output`, `transaction_schedule_tag`, `process_pending`), and holds back resize commits until visible tiled toplevels ack their `configure_serial` or `RESIZE_TIMEOUT` expires (`is_toplevel_ready`, `transaction_check_commit`), keeping `saved_tree` visible in the meantime. Also calls `cwc_toplevel_surface_send_frame_done` in `src/layout/bsp.c` and `src/layout/master.c` so occluded clients still commit their new size.
- **Visibility-aware idle inhibitor counting.** `consider`.
  - `src/desktop/idle.c` (`get_valid_idle_inhibitor_count`) skips idle inhibitors whose toplevel is not visible, so a background tab or hidden tag cannot block DPMS blanking.
- **Coalesced `frame` event emission for status-bar IPC.** `consider`.
  - `src/protocol/dwl_ipc_v2.c` (`output_update_idle_source`, `output_idle_send_frame`) sends tag, title, appid, and layout updates immediately, then queues a single idle callback to emit the concluding `frame` event once per event-loop turn instead of after every field change.
- **Per-tag layout modes.** `adopt` (already in `tam-pane 0.8.42`).
  - `defconfig/rc.lua` assigns layout modes (`MASTER`, `BSP`, `FLOATING`) per tag/workspace per screen. `tam-pane 0.8.42` already remembers each of its 4 layouts (`dwindle`, `master`, `scroller`, `monocle`) per tag.
- **Dynamic `dlopen` C plugin system.** `reject`.
  - `src/plugin.c` loads arbitrary shared objects at runtime (`RTLD_LAZY`) with init/exit hooks. `plugins/flayout.c` even carries a comment noting a crash when unregistering the currently active layout because the layout registry is a raw linked list (`src/layout/master.c`). `tam-pane` forbids unsafe native plugins in favor of sandboxed Lua 5.5 and small single-purpose modules.
- **Raw `luaL_dostring` Unix-socket IPC.** `reject`.
  - `src/ipc/server.c` accepts `IPC_EVAL` strings over a Unix socket and runs `luaL_dostring` directly on the compositor's unrestricted Lua state, allocates `BUFFER_SIZE` (`1e6`) per message, and does not check `read()` return values for `<= 0` before indexing `msg_buffer[read_len]`. `tam-pane 0.8.42` keeps a structured line-based Unix-socket IPC (`tam-pane msg`).

## Things to avoid

- **Global compositor and Lua state.** `src/luac.c`, `src/ipc/server.c`, and `src/desktop/transaction.c` rely on global `server`, `T`, and `g_config._L_but_better_to_use_function_than_directly`, and `src/layout/master.c` stores `resize_data_tile` and `layout_list` in file-scope globals. Violates `tam-pane`'s zero-global-state rule.
- **Unrestricted Lua runtime.** `src/luac.c` calls `luaL_openlibs(L)` with no instruction budget, wall-clock deadline, or memory cap, and exposes `spawn_with_shell`, `setenv`, `chvt`, and `unlock_session`. Unsafe compared with `tam-pane`'s budgeted, non-blocking Lua 5.5 sandbox.
- **Fixed-size stack arrays in layout code.** `src/layout/master.c` uses `struct cwc_toplevel *tiled_visible[50]` when arranging or resizing master/stack layouts, silently truncating past 49 tiled windows.
- **Heavy dependency stack.** Requires `wlroots`, `hyprcursor`, `cairo`, `pango`, `LGI`, `xkbcommon`, `XWayland`, and `xcb` (`README.md`). Conflicts with `tam-pane`'s standalone C17 stack on `libtam` + Mesa + direct `libinput`.
- **Unchecked IPC allocations and reads.** `src/ipc/server.c` allocates a 1 MB buffer on every client message, does not bound or frame reads, and writes `msg_buffer[read_len] = 0` without checking for `<= 0`.
- **In-compositor widget/Cairo plumbing.** `lib/wibox/` pulls AwesomeWM-style widget hierarchy code into the compositor's Lua library; `tam-pane` keeps bar, menu, and panel UI in `tam-dock` (D287).

## Where to look

- `src/luac.c` (`cwc_restart_lua`, `reregister_lua_object`, `luaC_reload`)
- `src/desktop/transaction.c` (`process_pending`, `transaction_commit`, `transaction_check_commit`)
- `src/desktop/idle.c` (`get_valid_idle_inhibitor_count`)
- `src/protocol/dwl_ipc_v2.c` (`output_update_idle_source`, `output_idle_send_frame`)
- `src/layout/bsp.c`, `src/layout/master.c`
- `src/ipc/server.c`, `src/plugin.c`, `plugins/flayout.c`
- `src/input/keybinding.c`, `defconfig/rc.lua`
