# B14: Outputs fail swapchain test and cannot enable after VT switch following resume

- **Status:** Reported
- **Severity:** critical
- **Affected versions:** 0.4.15 (wlroots 0.20.2-1)
- **Fixed in:** not fixed; permanent fix planned in [P8](../plans/P8-kms-backend.md)
- **Reported:** 2026-12-07, by Fred ("Ctrl + Alt + F1 is not getting me back to the graphical desktop that is running on tty1")
- **Found by:** Fred, on bosgame

## What happens

After an S3 suspend/resume, switching away from `tty1` to a text VT and
then switching back with `Ctrl+Alt+F1` leaves all displays blank. The VT
switch to `tty1` itself succeeds and `tam-pane` receives `new_output`
events for every connected monitor, but `on_new_output` (`src/monitor.c`)
fails to commit either the configured mode/state or the default fallback
for every output:

- wlroots logs `[ERROR] [types/output/swapchain.c:109] Swapchain for output '<name>' failed test`
- `tam-pane` logs `output <name>: configured mode/state rejected; using default`, repeats the swapchain test failure, and logs `output <name>: cannot enable`

`tam-pane` remains running on `tty1` with zero enabled monitors (`tam-pane msg monitors` is empty), while existing windows remain alive in the compositor with `monitor=` unset. Every subsequent switch away from `tty1` still logs `[backend/drm/drm.c:1385] connector <name>: Failed to disable CRTC <id>` for the previously assigned CRTCs (`114`, `120`, `108`), and every return to `tty1` fails the swapchain test again.

## What should happen

Switching back to `tty1` with `Ctrl+Alt+F1` after a suspend/resume re-enables all connected outputs and restores the desktop, just as it did before the suspend.

## Evidence

Journal: bosgame, boot `d881cd60-9245-4ff5-910c-e8ff8ea84dee`, 2026-12-07 `08:00:55` to `08:02:18` (running `/usr/bin/tamlinux/tam-pane` 0.4.15, PID `907196`, `wlroots0.20 0.20.2-1`).

- **Before resume (`07:17:11`, `07:17:45`, `07:19:53`):** Switching away from `tty1` and returning to `tty1` worked repeatedly on the same `tam-pane` process; `HDMI-A-1`, `DP-1`, and `DP-2` modeset cleanly each time.
- **Resume (`08:00:55`–`08:01:25`):** System woke from S3 (`suspend-then-hibernate` fell back to S3). No `amdgpu` or KIQ errors appeared in the kernel log.
- **Post-resume modeset anomaly (`08:01:33`–`08:01:40`):** After unlocking at `08:01:34`, `msi-mp161-resume-workaround` requested `DP-2 1920x1080@60`; `tam-pane` returned `ok` three times without logging a DRM modeset.
- **First VT switch away (`08:01:41`):** `main loop: one pass took 641 ms`, followed by `output HDMI-A-1 / DP-1 / DP-2: removed` and `Failed to disable CRTC 114 / 120 / 108`.
- **Three VT switches back (`08:01:44`, `08:01:59`, `08:02:11`):** Every return to `tty1` failed `Swapchain for output '...' failed test` and `cannot enable` on all three outputs (`HDMI-A-1`, `DP-1`, `DP-2`).
- **Live state captured on `tty2` before stopping the session (`08:11`–`08:12`):**
  - `/sys/class/drm/card1-{DP-1,DP-2,HDMI-A-1}` all reported `connected enabled On`.
  - `loginctl show-session 9` reported `VTNr=1`, `Type=wayland`, `State=online`, `Active=no`, `LockedHint=no`.
  - `tam-pane-session.scope` and `tam-pane-session.target` were active (`tam-pane` PID `907196` held `/dev/dri/card1` and `/dev/dri/renderD128` open).
  - `tam-pane msg monitors` returned empty output; `tam-pane msg windows` listed 2 live windows (`chromium`, `tam-last`) with `monitor=` empty.

## Steps to reproduce

Not yet reliably reproduced on demand. Triggered after an S3 suspend/resume followed by a VT switch away from `tty1` and back with `Ctrl+Alt+F1`.

## Cause

Root cause found 2026-12-07 (from the wlroots 0.20.2 source and the live
routing; not yet reproduced on demand). It is stale CRTC routing after a
VT switch. wlroots keeps its connector-to-CRTC assignment across a
session pause, because the disable fails while the session is inactive.
The kernel console re-routes the connectors (bosgame: HDMI-A-1→108,
DP-1→114, DP-2→120). wlroots never re-reads that routing on resume.
After the resume hotplugs had changed wlroots' assignment
(HDMI-A-1→114, DP-1→120, DP-2→108), every per-output enable tried to
take a CRTC the kernel still had on another connector, and the kernel
rejected it. The full analysis and the fix are in
[P8-kms-backend.md](../plans/P8-kms-backend.md). The earlier analysis
follows.

Unknown, with two distinct phases identified in follow-up analysis of the 2026-12-07 incident:

1. **Kernel/GPU ruled out as hung:** Zero `amdgpu`/KIQ errors appeared after S3 wake, all three DRM connectors reported `connected enabled On`, and stopping + restarting `tam-pane` at `08:16:14` immediately restored all three outputs without a reboot. The wedge lived inside the running `tam-pane` / `wlroots 0.20` process state.
2. **Phase 1 — Blank screens right after `tam-hide` unlock (`08:01:34`):** Fred saw `tam-hide`'s password oval on `DP-2` on an otherwise blank screen and believes the screens stayed blank immediately after unlocking at `08:01:34` (just 1 second after `DP-1` hot-plugged back at `08:01:33`). In `src/session_lock.c` (`on_lock_unlock`, lines 169–187), unlocking re-enables non-lock layers but never wakes monitors that may still be `idle_powered_off` (`src/idle.c:89-95`) and never forces a full-output damage/frame (`wlr_damage_ring_add_whole` + `wlr_output_schedule_frame`).
3. **Phase 2 — Permanent 0-monitor wedge on VT return (`08:01:41`–`08:02:13`):** Before suspend (`07:16:53`–`07:20:59`), four VT switches succeeded with CRTCs `HDMI-A-1=108`, `DP-1=114`, `DP-2=120`. At `07:21:18`–`07:21:19`, night light was toggled (`4000K` → `6500K`), advancing `s->gamma_serial` to `2` (`6b4c77c`). After S3 wake (`08:01:25`–`08:01:33`), `DP-1` and `HDMI-A-1` hot-unplugged and returned, rotating CRTCs to `HDMI-A-1=114`, `DP-1=120`, `DP-2=108`. After the `08:01:41` VT switch away (`641 ms` pass + `Failed to disable CRTC 114/120/108`), `wlr_output_commit_state` in `apply_monitor_rule_to_output` (`src/monitor.c:606-632`) failed `wlr_output_configure_primary_swapchain` / `wlr_output_test_state` for every output on `new_output`, and `on_new_output` returned early with no retry.

## Investigation ideas and candidate fixes

1. **Force idle wake + full repaint on session unlock (`src/session_lock.c`, `src/idle.c`):** Have `on_lock_unlock()` call `end_blank(s)` (via a `tp_idle_wake(s)` helper) and invalidate full-output damage + schedule frames on all enabled monitors so monitors returning while blanked/locked cannot remain dark after unlock.
2. **Skip redundant identity gamma commits on new outputs (`src/monitor.c`, `6b4c77c`):** When `s->gamma_temp == TP_GAMMA_TEMP_IDENTITY`, initialize `m->gamma_serial = s->gamma_serial` in `on_new_output()` so freshly added outputs do not issue an unnecessary `wlr_output_state_set_color_transform(&state, NULL)` commit on their first frame.
3. **Diagnose and harden `on_new_output()` swapchain failures (`src/monitor.c:611-632`):**
   - Investigate why wlroots 0.20 `drm_connector_test()` rejected all three outputs simultaneously after CRTC rotation + `Failed to disable CRTC` (stale CRTC/atomic state, modifier mismatch, single-output commit ordering vs. `wlr_backend_test` / `wlr_backend_commit_outputs`, or wedged GBM/EGL allocator state after S3).
   - Log output mode, `render_format`, and session/allocator state when `cannot enable` triggers, and add a bounded delayed retry (and/or renderer/allocator recovery if all outputs fail to enable on an active session) rather than permanently leaving `tam-pane` with 0 monitors.

## Fix and verification

Not yet fixed.
