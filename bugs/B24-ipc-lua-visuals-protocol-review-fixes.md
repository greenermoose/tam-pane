# B24: Code-review fixes across IPC, Lua, visuals, workspace, pointer, and text-input

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.4.0–0.7.45
- **Fixed in:** 0.7.46
- **Reported:** 2026-12-09, by code review
- **Found by:** 0.7.46 codebase audit

## What happens

1. `src/ipc.c`: `ipc_client_queue()` did not compact `c->wbuf` on partial
   writes, allowing unbounded buffer growth under sustained partial writes.
2. `src/ipc_proto.c`: `next_token()` silently truncated overlong tokens
   instead of failing, and `TP_EVENT_DESKTOP_CLICK` was missing from
   `all_subscribable_mask()`.
3. `src/lua.c`: `l_tp_read_file()` could leak the malloc'd read buffer if
   `lua_pushlstring()` threw `LUA_ERRMEM`.
4. `src/visuals.c` & `src/backend/scene.c`: gamma commit fallback leaked
   a `wlr_color_transform` reference (`state.color_transform = NULL`
   instead of `wlr_output_state_set_color_transform(&state, NULL)`), and
   `tp_visuals_commit_output()` did not fall back on rotated/flipped outputs.
5. `src/workspace.c`: `ext_workspace_handle_v1.deactivate` on an
   already-inactive workspace toggled it active.
6. `src/input/pointer.c`: `try_begin_grab()` committed grab state before
   cursor validation, and tiled drops did not refocus the pointer after
   rearranging windows.
7. `src/text_input.c`: `tp_text_input_finish()` did not drain remaining
   `text_inputs` or `popups`.
8. `src/layer.c`: `layer_surface_box()` could pass negative dimensions as
   huge `uint32_t` values when margins exceeded bounds.
9. `src/server.c`: `create_backend()` could leak unadded sub-backends or
   `drm_fd` on error, and `tp_server_finish()` skipped visuals/chord
   cleanup on early display-creation failure.

## What should happen

Each subsystem handles partial writes, OOM, transforms, deactivation,
teardown, and error paths without leaks or silent corruption.

## Steps to reproduce

Trigger each path via unit tests or edge-case client requests (overlong
IPC token, rotated monitor with visuals enabled, `deactivate` on inactive
workspace, or `tp.read_file` under tight Lua memory limit).

## Cause

Edge-case omissions identified during the 0.7.46 codebase audit.

## Fix and verification

Fixed in `0.7.46`, including shared `tp_gamma_commit_output()` in
`src/gamma.c`. Verified with `make test`.
