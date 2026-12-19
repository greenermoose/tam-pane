# somewm

*Notes from source: https://github.com/trip-zip/somewm, read at commit `9a0bc94` (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, dynamic tiling with AwesomeWM-style tags and Lua-implemented layouts (`tile`, `fair`, `spiral`, `corner`, `magnifier`, `max`, `floating`, and a scrolling `carousel`).
- **Language, config & size:** C and Lua (`rc.lua` compatible with AwesomeWM 2.x API); ~66,519 lines of C/H (excluding `third_party/`, `subprojects/`, and `tests/`) plus ~63,294 lines of Lua under `lua/`.
- **License & status:** GPLv3 (`LICENSE`, Copyright © 2025 somewm team); active (2.x branch).
- **Foundation / base:** wlroots 0.20.2+ (with fallback download), mandatory XWayland (`xcb`, `xcb-icccm`), `xkbcommon`, `pixman`, `cairo`, `glib`, LGI, and LuaJIT preferred or Lua 5.5–5.1 (`meson.build:91-104`); Meson build wrapped by `Makefile`.
- **Repository:** https://github.com/trip-zip/somewm
- **Scope:** Full AwesomeWM Lua API compatibility on Wayland, including an in-process widget/bar system (`wibox`/`drawin`), notifications, signal-driven object model, and live config reload.

## Ideas worth taking

- **Inode-checked Unix-socket probing before unlinking.** `consider` *(check against `tam-pane`'s IPC startup/cleanup)*.
  - `ipc_probe_socket()` connects to check whether another live compositor owns the socket (retrying briefly during shutdown handover) and records `ipc_socket_stat` so cleanup only unlinks its own inode. Prevents clobbering a sibling compositor's IPC socket.
  - Source: `ipc.c:60-150`.
- **Line-based text IPC with event subscriptions.** `adopt` *(already in `tam-pane`, 0.2.3)*.
  - Uses a simple line-oriented Unix-socket protocol (`COMMAND [ARGS...]\n`, `STATUS ...\n\n`, `EVENT <type> <json>\n`) that validates the `tam-pane` choice to skip binary framing.
  - Source: `ipc.c` (495 lines).
- **Deferred C-to-Lua event queue drained at frame boundary.** `consider` *(evaluate against `tam-pane`'s Lua event delivery)*.
  - C code pushes typed `SIG_*` events into a flat dynamic array (`queue_buf`) and drains them outside Wayland event handlers, ensuring C and Lua call stacks never interleave or re-enter mid-mutation.
  - Source: `event_queue.c` (422 lines).
- **Pre-execution static config scanner (`--check`).** `consider` *(adaptable to `tam-pane`'s Lua config validation)*.
  - Scans `rc.lua` against a table of known problematic/hanging patterns with severity levels (`SEVERITY_INFO`, `WARNING`, `CRITICAL`) before running it, paired with `somewm --check`.
  - Source: `luaa.c:3563-3581`, `README.md`.
- **Carousel/scrolling layout parameters in Lua.** `consider` *(reference for `tam-pane`'s `scroller` layout tuning)*.
  - Exposes `center_mode` (`"never"`, `"always"`, `"on-overflow"`, `"edge"`), `width_presets`, `peek_width`, and `dynamic_peek_width` using weak-keyed per-tag state so removed tags are garbage-collected automatically.
  - Source: `lua/awful/layout/suit/carousel.lua:45-92`.

## Things to avoid

- **In-process desktop shell, widget toolkit, and LGI.**
  - Pulling bars, menus, notifications, and Cairo rendering into the compositor duplicates what `tam-dock` already keeps cleanly out-of-process in Tamlinux (D287), and forces fragile workarounds like `lgi_closure_guard.c` (485 lines of `LD_PRELOAD` `ffi_prep_closure_loc` interposition just to stop stale LGI closures from SEGVing on hot-reload).
- **Unrestricted `luaL_openlibs` and `SIGALRM`/`siglongjmp` timeouts.**
  - `luaa.c:3381` opens all Lua standard libraries, and `luaa.c:3545-3561` resorts to `SIGALRM` + `siglongjmp` to abort hung configs because `lua_sethook` is unreliable under LuaJIT. `tam-pane` uses Lua 5.5 directly with a deterministic instruction hook, wall-clock deadline (including pattern matching), memory cap, and no blocking calls.
- **Reaching into wlroots private struct layouts.**
  - `somewm_api.c:40-53` duplicates wlroots' private `struct kb_group_device` verbatim to iterate member keyboards — brittle across library updates.
- **Global state and oversized Lua runtime files.**
  - `globalconf.h` (436 lines) concentrates mutable globals (`globalconf`, `selmon`, `mons`, `seat`), and `luaa.c` is 7,302 lines. Conflicts with `tam-pane`'s zero-global-state, `<= ~800`-line module standard.
- **Mandatory XWayland, GLib, Cairo, xkbcommon, and LuaJIT preference.**
  - Adds large runtime dependencies and GPLv3 copyleft scope far outside `tam-pane`'s lean C17 + `libtam` + Mesa + direct `libinput` + Lua 5.5 design.

## Where to look

- `ipc.c` (line protocol and `ipc_probe_socket` inode guard)
- `event_queue.c` (deferred `SIG_*` queue separating C and Lua stacks)
- `lua/awful/layout/suit/carousel.lua` (scrolling centering modes and peek width)
- `luaa.c` (lines 3381, 3545–3581: `luaL_openlibs`, `SIGALRM` timeout, config scanner)
- `lgi_closure_guard.c` (cautionary tale for FFI closures across Lua reload)
- `keygrabber.c` (Wayland keyboard grab abstraction)
- `somewm_api.c` (public C-to-Lua surface and private struct mirror)
- `globalconf.h` (global state layout)
