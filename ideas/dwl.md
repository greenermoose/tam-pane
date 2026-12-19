# dwl

*Notes from source: https://codeberg.org/dwl/dwl, read at commit `666a0c4` (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, dynamic (tags, master-stack, monocle, floating).
- **Language / config / size:** C; compile-time `config.h` (from `config.def.h`). 5,228 lines total across `dwl.c` (3,931), `client.h` (409), `ime.h` (639), `util.h` (70), and `config.def.h` (179) — nearly double the original 2,000 SLOC goal noted in `README.md`.
- **License & status:** GPL v3 (`LICENSE`, plus `LICENSE.dwm`, `LICENSE.sway`, `LICENSE.tinywl`); active (`CHANGELOG.md` is at 0.9, wlroots 0.20).
- **Foundation / base:** wlroots 0.20, `libinput`, `xkbcommon`, optional XWayland (`config.mk`).
- **Repository:** https://codeberg.org/dwl/dwl
- **Scope:** dwm for Wayland — minimal tiling compositor delegating bars and extra features to external clients and the `dwl-patches` ecosystem. MangoWM grew out of it.

## Ideas worth taking

- **Small size as a design rule.** `adopt`.
  - dwl stays compact by keeping features out of core and pushing optional behavior into patches (`README.md`). `tam-pane` keeps the same discipline through small single-purpose modules (<= ~800 lines) and a plain Make build.
- **Tags and per-monitor tag sets.** `adopt` (P1, through MangoWM; already in `tam-pane 0.8.42`).
  - `dwl.c` models visibility with a bitmask `tagset[seltags]` per monitor (up to 31 tags, default `TAGCOUNT` 9 in `config.def.h`). `tam-pane 0.8.42` has 9 tags with Set/Mirror/Omarchy multi-display modes.
- **The clean teardown order.** `adopt` (P1, 0.0.1).
  - Verified in `cleanup()` (`dwl.c`): `cleanuplisteners()`, destroy XWayland if enabled, `wl_display_destroy_clients()`, SIGTERM and `waitpid()` the `-s` startup child, destroy cursor manager, keyboard group, and IME relay, explicitly `wlr_backend_destroy(backend)` before display teardown, remove transaction event sources and release `ghosts`/`offmons` arrays, `wl_display_destroy(dpy)`, and finally `wlr_scene_node_destroy(&scene->tree.node)`.
- **A status line on stdout for bars.** `consider` (P3 IPC; `tam-pane 0.8.42` uses line-based Unix-socket IPC `tam-pane msg` for `tam-dock`).
  - `printstatus()` (`dwl.c`) emits simple text lines per monitor (`title`, `appid`, `fullscreen`, `floating`, `selmon`, `tags`, `layout`) and flushes. Notably, `run()` calls `fd_set_nonblock(STDOUT_FILENO)` (closing stdout if that fails) so a startup command that ignores stdin cannot deadlock the compositor.
- **Bounded resize transactions with snapshots and unmapped ghosts.** `consider`.
  - `dwl.c` (`resize()`, `transactioncheck()`, `transactionapply()`, `snapshot()`) holds back geometry updates for up to `TRANSACTION_TIMEOUT` (100 ms) while visible clients redraw at their new size, keeping snapshots of resizing surfaces and `ghosts` of unmapped clients visible until ready. Critically, `transactioncheck()` does not restart the timer on subsequent layout updates so delay stays bounded, and `resize()`/`transactioncommit()` still send `frame_done` to hidden snapshotted surfaces so clients are not starved.
- **Overflow-safe min/max size clamping.** `adopt`.
  - `applybounds()` (`dwl.c`) clamps client dimensions to a minimum of `1 + 2 * bw` and checks `2 * (int)c->bw <= INT_MAX - max.width` before adding border width to client-supplied `max` hints (some clients send `INT_MAX`).
- **Distinguishing asleep outputs from disabled outputs.** `consider`.
  - `powermgrsetmode()` and `updatemons()` (`dwl.c`) track `m->asleep` separately from disabled outputs so DPMS blanking does not tear down layer surfaces or migrate clients off a sleeping monitor, and `offmons` remembers outputs explicitly turned off by clients so waking does not unexpectedly re-enable them.
- **Visibility-gated idle inhibitor check.** `consider`.
  - `checkidleinhibitor()` (`dwl.c`) ignores idle inhibitors attached to invisible scene nodes unless `bypass_surface_visibility` is enabled in `config.def.h`, avoiding blocked blanking from hidden tags.

## Things to avoid

- **One source file with global state.** `dwl.c` has grown to 3,931 lines and dozens of file-scope statics (`dpy`, `backend`, `scene`, `seat`, `clients`, `fstack`, `selmon`, `ghosts`, `offmons`). Does not scale to `tam-pane`'s scope or zero-global-state rule.
- **Features as patches.** `dwl-patches` causes merge conflicts across updates; `tam-pane` keeps features as modules behind settings.
- **Compile-time `config.h` configuration.** Requires recompiling and restarting the entire Wayland session (`README.md`); `tam-pane 0.8.42` uses live-reloaded, sandboxed Lua 5.5.
- **External compositor framework dependencies.** Relies on wlroots, `xkbcommon`, and optional XWayland, all excluded from `tam-pane`.
- **Single-pointer-to-client blocking risk in startup pipe.** Even though `dwl.c` sets `STDOUT_FILENO` non-blocking, piping status over a single fixed child's stdin couples bar lifetime to compositor launch (`-s`). A separate Unix socket (`tam-pane msg`) lets `tam-dock` reconnect freely.

## Where to look

- `dwl.c` (`setup`, `run`, `cleanup`, `cleanuplisteners`, `arrange`, `tile`, `resize`, `snapshot`, `transactioncheck`, `transactionapply`, `printstatus`, `applybounds`, `checkidleinhibitor`, `powermgrsetmode`, `updatemons`, `setmonoff`)
- `config.def.h`
- `CHANGELOG.md`
- `README.md`
