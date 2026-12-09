# B22: Monitor removal while locked causes UAF and monitor disable leaks state

- **Status:** Fix available
- **Severity:** critical
- **Affected versions:** 0.7.31–0.7.45
- **Fixed in:** 0.7.46
- **Reported:** 2026-12-09, by code review
- **Found by:** 0.7.46 codebase audit

## What happens

1. When a monitor is removed while the session is locked, `monitor.c:on_destroy`
   frees `m` before `wlr_session_lock_surface_v1`'s destroy listener runs,
   and then calls `tp_session_lock_arrange(s)`, which dereferences freed
   `ls->mon->area`.
2. Disabling a monitor via `tp_monitor_set_enabled(..., false)` or
   `tp_monitor_output_management_state(..., false)` does not clean up
   visuals animations/ghosts or presentation copies on `m`, and
   `tp_monitor_set_enabled` removes `m->output` from `output_layout`
   before displacing clients and updating `s->selmon`.

## What should happen

Lock surfaces detach from a destroyed monitor before `free(m)`, and
disabling a monitor cleans up visuals/presentations and displaces clients
before layout removal.

## Steps to reproduce

Lock the session with `ext-session-lock-v1` and hot-unplug a monitor, or
disable an output while an animation or presentation copy is active.

## Cause

Missing `tp_session_lock_monitor_destroy()` in `src/session_lock.c` and
divergent teardown sequences in `src/monitor.c`.

## Fix and verification

Fixed in `0.7.46`: added `tp_session_lock_monitor_destroy()` and unified
monitor deactivation in `src/monitor.c:deactivate_disabled_monitor()`.
Verified with `make test`.
