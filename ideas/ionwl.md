# IonWL

*Notes from source: https://codeberg.org/ideasman42/IonWL, read at commit `af5af2a` (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, manual tabbed (Ion3-style: split screen into fixed frames, windows open as tabs inside frames with no automatic rearrangement; floating layer and scratch overlay workspaces).
- **Language / config / size:** Rust with embedded Python 3.14+ scripting API (`config/default/ion_init.py`). About 137,326 lines of Rust across `src/` and `crates/` (includes unit tests) and 416 lines of Python under `config/`.
- **License & status:** GPL v3 or later (`LICENSE`, `readme.rst`); active.
- **Foundation / base:** Smithay, `calloop`, Python 3.14+ (PyO3), `libseat`, `libinput`, `udev`, optional XWayland.
- **Repository:** https://codeberg.org/ideasman42/IonWL
- **Scope:** Full-featured Ion3-inspired manual tiling compositor with extensive architecture documentation, threaded DRM rendering, Python API, Unix-socket IPC (`ionwl-cmd`), and five test harnesses.

## Ideas worth taking

- **DPMS blank/restore ownership and anti-lockout wake.** `adopt`.
  - `src/state/dpms.rs` cleanly separates explicit user DPMS requests from idle blanking: `outputs_dpms_blank()` returns the exact list of outputs that *idle* powered off, `outputs_dpms_restore()` wakes only those (so a monitor the user deliberately disabled stays off), and `output_dpms_apply()` removes an explicitly toggled output from the idle-restore set. If *all* outputs are off when input arrives, `outputs_dpms_wake_if_none_powered()` turns them all back on so the user is never stuck typing blind. `pointer_confine_to_displayed()` relocates the pointer off a newly powered-off output. Directly strengthens `tam-pane`'s DPMS blanking/wake design.
- **Hardened Unix-socket IPC server hygiene.** `adopt`.
  - `src/ipc/server.rs` implements a textbook local-socket server: owner-only socket mode (`0600`), warning if the parent directory is not private `0700` (`socket_dir_check`), `SO_PEERCRED` UID verification (`peer_is_user`), stale-socket connect probe that deletes an existing path *only* on `ConnectionRefused` (never on permission/timeout errors), length-prefixed framing with `MAX_REQUEST_LENGTH` cap, non-blocking `MSG_DONTWAIT | MSG_NOSIGNAL` final sends (`send_final`), and a bounded newest-first shutdown flush (`RELAY_FINISH_TIMEOUT`) so `quit` still delivers its `ok` reply. Worth mirroring in `tam-pane`'s Unix-socket IPC.
- **Drop-guarded revision tracking and `SyncGate`.** `consider`.
  - `src/state/revisioned.rs` pairs derived mirrors with `Revisioned<T>` (private inner value whose `u64` revision bumps on drop only if `DerefMut` was actually used, eliminating forgotten manual bumps) and `SyncGate<T>` (records the input token *before* running the pass so a pass never latches a post-write value). Clean pattern in C via an explicit setter/dirty-epoch helper.
- **Remembered float/fullscreen return origin.** `consider`.
  - `src/tiling/frame.rs` stores separate `TileOriginSlot::Float` and `TileOriginSlot::Fullscreen` hints (`window_id`, `frame_id`, `tab_index`) and clears stale origins when the window is removed. Restoring a window from floating or fullscreen puts it back where it came from rather than guessing.
- **Clamped split geometry and `DividerEdges`.** `consider`.
  - `src/tiling/split.rs` (`split_rects`) clamps the max child's *origin* as well as its size so deeply nested splits squeezed below divider width collapse cleanly onto the far edge instead of landing outside their parent rect. `DividerEdges` records which edges touch a divider rather than an output boundary so inner borders avoid screen edges.
- **Explicit invariant-checking taxonomy.** `consider`.
  - `doc/architecture/readme.rst` classifies every duplicated-state invariant as *type-enforced*, *construction-enforced*, *oracle-checked* (debug-only checks, noting which ones have *witnessed* corruption tests proving they can fire), or *unchecked*. Valuable discipline for keeping `tam-pane` maintainable.
- **Manual Ion3 split-frame/tabbed tiling model.** `reject`.
  - IonWL's core model requires manual splitting and tab management with zero automatic rearrangement (`readme.rst`). `tam-pane 0.8.42` intentionally uses 4 dynamic/automatic layouts (`dwindle`, `master`, `scroller`, `monocle`) remembered per tag.
- **Embedded Python configuration API.** `reject`.
  - Python 3.14+ via PyO3 (`config/default/ion_init.py`, `src/python/`). Plan 68 forbids Python in Tamlinux repositories, and `tam-pane` uses embedded Lua 5.5 with instruction, wall-clock, and memory limits.

## Things to avoid

- **Unbounded code and runtime weight.** About 137k Rust lines (`src/tiling/split.rs` alone is 1,599 lines) plus Python 3.14+, Smithay, and optional XWayland — far heavier than `tam-pane`'s compact C17 stack.
- **Arbitrary-authority IPC execution.** `src/ipc/server.rs` explicitly notes that the socket runs arbitrary Python with the compositor's full authority (`ionwl-cmd python-exec`). Even with `0600` + `SO_PEERCRED`, `tam-pane` avoids arbitrary code execution over IPC.
- **Global/thread-local interpreter coupling.** `doc/architecture/readme.rst` notes that config state lives inside the process-wide Python interpreter and PyO3 proxy objects re-resolve state via a thread-local `StateAccessor`. Conflicts with `tam-pane`'s zero-global-state architecture and clean Lua reload.
- **No mixed-DPI support.** Because IonWL shares workspaces across outputs with unified tiling (`doc/architecture/readme.rst`), it forces the highest scale across all outputs rather than supporting per-monitor scaling.
- **No scroll bindings and pointer-centric touch.** `doc/architecture/readme.rst` notes touch only forwards to clients and keymaps cannot bind scroll events.

## Where to look

- `src/state/dpms.rs` (`output_dpms_apply`, `outputs_dpms_blank`, `outputs_dpms_restore`, `outputs_dpms_wake_if_none_powered`)
- `src/ipc/server.rs` (`RequestFrame`, `peer_is_user`, `socket_dir_check`, `send_final`, `IpcServer::new`, `Drop`)
- `src/state/revisioned.rs` (`Revisioned`, `SyncGate`)
- `src/tiling/frame.rs` (`TileOrigin`, `TileOriginSlot`, `Frame`)
- `src/tiling/split.rs` (`split_rects`, `DividerEdges`)
- `doc/architecture/readme.rst` (invariants, testing harnesses, limitations)
- `config/default/ion_init.py`, `readme.rst`
