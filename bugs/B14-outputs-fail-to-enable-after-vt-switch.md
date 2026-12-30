# B14: Outputs fail swapchain test and cannot enable after VT switch following resume

- **Status:** Fix available
- **Severity:** critical
- **Affected versions:** 0.4.15 (wlroots 0.20.2-1)
- **Fixed in:** 0.5.4 (`a468e15`, native KMS backend replacing wlroots DRM)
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

- **K0 on-demand reproduction (2026-12-07 `08:59:24`–`08:59:50`, same boot `d881cd6092454ff5910ce8ff8ea84dee`, `tam-pane` PID `936228`, `drm.debug=0x14`):**
  - Baseline `modetest -M amdgpu -e`: `HDMI-A-1` (encoder `127`) → `108`, `DP-1` (`138`) → `114`, `DP-2` (`147`) → `120`.
  - After simulated hot-unplug of `DP-1` and `DP-2` and reverse-order hot-replug (`DP-2` first, then `DP-1`), `modetest -M amdgpu -e` showed `HDMI-A-1` → `108`, `DP-1` → `120`, `DP-2` → `114`.
  - Switching to `tty2` (`08:59:43`) logged `Failed to disable CRTC 108 / 120 / 114`.
  - Returning to `tty1` (`08:59:49`):
    - Unrotated `HDMI-A-1` (CRTC `108`, matching console) modeset cleanly and showed the graphical desktop.
    - Rotated `DP-1` (wlroots linking `CONNECTOR:139` to `CRTC:120`) failed kernel atomic check with `[CRTC:114:crtc-1] enabled/connectors mismatch (1/0)` → `drm_atomic_helper_check_modeset() failed: -EINVAL` (`-22`), and wlroots logged `Swapchain for output 'DP-1' failed test` / `cannot enable`.
    - Rotated `DP-2` (wlroots linking `CONNECTOR:148` to `CRTC:114`) failed kernel atomic check with `[CRTC:120:crtc-2] enabled/connectors mismatch (1/0)` → `drm_atomic_helper_check_modeset() failed: -EINVAL` (`-22`), and wlroots logged `Swapchain for output 'DP-2' failed test` / `cannot enable`.
    - Both `DP-1` and `DP-2` stayed on the VT console while `HDMI-A-1` displayed the desktop.

## Steps to reproduce

Verified on demand on `bosgame-tamlinux` (`amdgpu`, `tam-pane` `0.4.15`, `wlroots0.20` `0.20.2-1`, 2026-12-07). Note that `tam-pane msg dispatch monitor disable/enable` alone does not rotate CRTCs in wlroots 0.20; a real hotplug (disconnect + reconnect) is required:

1. Check baseline encoder→CRTC routing: `modetest -M amdgpu -e` (on bosgame: `127` `HDMI-A-1` → `108`, `138` `DP-1` → `114`, `147` `DP-2` → `120`).
2. *(Optional, for kernel atomic logs)* As root: `printf '0x14\n' > /sys/module/drm/parameters/debug`.
3. Simulate hot-unplug of `DP-1` and `DP-2` (as root):
   - Write `off` to `/sys/class/drm/card1-DP-1/status` and `/sys/class/drm/card1-DP-2/status`.
   - Write `1` to `/sys/kernel/debug/dri/1/DP-1/trigger_hotplug` and `/sys/kernel/debug/dri/1/DP-2/trigger_hotplug`, then wait ~2s.
4. Simulate hot-replug in reverse order (`DP-2` first, then `DP-1`):
   - Write `detect` to `card1-DP-2/status` and `1` to `DP-2/trigger_hotplug`, wait ~2s.
   - Write `detect` to `card1-DP-1/status` and `1` to `DP-1/trigger_hotplug`, wait ~2s.
5. Verify rotation with `modetest -M amdgpu -e` (`138` `DP-1` → `120`, `147` `DP-2` → `114`).
6. Switch to `tty2` (`Ctrl+Alt+F2`), wait ~3s, then switch back to `tty1` (`Ctrl+Alt+F1`).
7. Observe: `HDMI-A-1` (unrotated) returns to the desktop; `DP-1` and `DP-2` fail `Swapchain for output '...' failed test` / `cannot enable` and remain on the VT console.
8. Reset `drm.debug` to `0` if enabled, and recover from `tty2` by stopping `tam-pane-session.target tam-pane-session.scope` and running `tam-desktop` on `tty1`.

## Cause

Root cause confirmed on demand 2026-12-07 (K0 reproduction on bosgame, boot `d881cd6092454ff5910ce8ff8ea84dee`, `08:59:24`–`08:59:50`). It is stale CRTC routing after a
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

Fixed in `0.5.4` (P8 K5, commit `a468e15`), which retired the wlroots DRM
backend in favour of `tam-pane`'s own native KMS backend (`src/backend/kms_resume.c`):

- `tp_kms_on_pause` marks `snapshot_valid = false` and makes no commits while
  inactive.
- `tp_kms_attempt_resume_restore` discards cached CRTC routing, re-reads fresh
  kernel state (`tp_kms_refresh_snapshot`), and restores all enabled outputs in
  one whole-device atomic commit (`tp_kms_run_modeset_with_ladder`), with
  DRM-master retry (`B42`, `0.7.53`).
- Covered by the 3-output (`HDMI-A-1`, `DP-1`, `DP-2`) pause/resume and CRTC
  routing tests in `tests/test_kms_backend.c`.
- Not yet explicitly closed as `Verified` against the K0 reproducer on a
  packaged build; no recurrence reported since moving to native KMS in 0.7.27
  and 0.9.1.
