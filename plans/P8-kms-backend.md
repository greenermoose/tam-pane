# P8: Own the KMS output backend (fixes B14)

**Status:** done (K0–K5 done 2026-12-07; wlroots DRM path retired in
`0.5.4`; B14 and Fault L stay open until the `tam` KMS backend holds
across a fair window of resumes). Decided by Fred 2026-12-07: P8 runs
as `0.5.x` ahead of P6's input step, and goes straight to K1 with no
wlroots stopgap.

## Goal

Replace wlroots' DRM backend with a Tamlinux KMS output backend. The
backend has two parts: a libtam `tam_kms` module and a thin tam-pane
adapter. Its design makes B14 impossible: after every session resume it
re-reads the kernel's routing, then commits the whole device in one
atomic request.

This is the first slice of P6's 0.7.x step, brought forward. It plugs
into wlroots through its public backend interface
(`wlr/backend/interface.h`, `wlr/interfaces/wlr_output.h`). So it ships
while wlroots still provides the renderer, allocator, scene graph and
protocols, and it does not wait for P6's input or protocol steps. The
libtam part survives the later removal of wlroots. The adapter is the
only code that gets thrown away.

## Why: the B14 root cause

[B14](../bugs/B14-outputs-fail-to-enable-after-vt-switch.md) is Tamlinux
Fault L. The cause below comes from reading the wlroots 0.20.2 source and
from the live routing on bosgame. It has not yet been reproduced on demand
(see K0).

1. When the session is paused (VT switch away), wlroots 0.20
   (`backend/drm/backend.c`, `handle_session_active`) destroys every
   output. `drm_connector_destroy_output` calls `dealloc_crtc`. Its
   disable commit fails because the session is inactive, which is the
   "Failed to disable CRTC" line in every switch-away log, even
   healthy ones. `conn->crtc` is cleared only when a disable commit
   succeeds (`drm.c`, `conn->crtc = NULL` in the apply path), so wlroots
   keeps its old connector-to-CRTC assignment.
2. The kernel console then re-routes the connectors its own way. On
   bosgame that is HDMI-A-1 to CRTC 108, DP-1 to 114 and DP-2 to 120
   (`modetest -M amdgpu -e`, encoder `crtc` column).
3. wlroots reads the kernel's routing only in `create_drm_connector`, at
   startup. It never reads it again on resume (`scan_drm_connectors`
   reuses existing connectors).
4. Before the suspend, wlroots' assignment matched the console's,
   because it had been read from the console at startup. So switching
   VTs worked. The hotplugs and re-enables during resume (DP-1 and
   HDMI-A-1 dropped and returned) changed wlroots' assignment to
   HDMI-A-1→114, DP-1→120 and DP-2→108.
5. On the return to tty1, tam-pane enables each output with its own
   commit (`on_new_output`, `src/monitor.c`). Each test commit moves one
   connector onto a CRTC that the kernel still has on a different
   connector. That leaves the other CRTC active with no connector, and
   the encoders cannot clone (`possible clones` 0x1/0x2/0x4). The
   kernel's atomic check rejects every attempt. wlroots reports this as
   "Swapchain for output failed test". tam-pane gives up, the stale
   assignment never changes, and every later VT return fails the same
   way.
6. Restarting tam-pane works because the new process reads the kernel's
   routing at startup.

The night-light gamma commit (`6b4c77c`), the GPU and the kernel are not
involved. Upstream wlroots master (checked 2026-12-07) has no fix.

## Design rules

These rules are the acceptance target. A reviewer should be able to
check each one in the code.

- **R1 Read the kernel after every resume.** When the session becomes
  active, discard all cached routing and read it fresh: connector
  `CRTC_ID`, CRTC `ACTIVE` and `MODE_ID`, plane `CRTC_ID` and `FB_ID`.
  Routing is never trusted across a pause.
- **R2 Modeset the whole device.** Every commit with `ALLOW_MODESET`
  names every connector and CRTC the backend drives. It also explicitly
  turns off whatever the previous master left lit and we do not use:
  CRTC `ACTIVE=0` and `MODE_ID=0`, plane `FB_ID=0` and `CRTC_ID=0`,
  connector `CRTC_ID=0`. A modeset never names one connector alone.
  Page flips without a modeset may stay per-output.
- **R3 Solve routing over all enabled connectors.** A pure function
  takes the kernel snapshot and the desired outputs and returns the
  assignment. It keeps the kernel's current routing where possible (no
  flicker at handoff), then the previous assignment, then a stable order
  using `possible_crtcs`.
- **R4 Test before commit, with a fallback ladder.** Run `TEST_ONLY`
  first. If the test fails:
  1. Solve again ignoring all previous routing.
  2. Try each output's preferred mode.
  3. Leave that output off and report it.

  Swapchain modifier fallback stays in wlroots
  (`wlr_output_configure_primary_swapchain`). Never fail silently.
- **R5 Never touch the device while paused.** On pause, cancel pending
  page flips, mark the snapshot unknown, and make no commits. "Failed to
  disable CRTC" disappears from the logs.
- **R6 Outputs survive a pause.** Do not destroy `wlr_output`s on a VT
  switch away. On resume, the backend restores every output's last
  committed state in one R2 commit: enabled, mode, gamma LUT, and its
  last front buffer. It then sends frame events so tam-pane repaints.
  Monitors, tags and window placement stay intact. Only if the restore
  falls through the whole R4 ladder for an output does the backend
  destroy that output and announce it again later.
- **R7 Errors carry facts.** Every failed test or commit logs errno, the
  connector, CRTC and plane IDs, the mode and the format at warning
  level. B14 had only a generic wlroots line.
- **R8 Queue hotplugs that arrive while paused.** Apply them after the
  resume restore with a rescan, never before it.

## Architecture

**libtam `tam_kms` (new, compositor mode).** This module lives beside
the console-handoff `tam_display` and reuses its discovery and property
code (`src/tam_display_kms.c`, `src/tam_display_atomic.c`). It does not
depend on wlroots. It covers:

- Device state from a caller-supplied fd: resources, a property-ID
  cache, `IN_FORMATS` parsing.
- A snapshot read (R1).
- A pure routing solver (R3).
- A pure request builder that turns a desired configuration into a list
  of (object, property, value) entries (R2).
- `apply` with the flags `TEST_ONLY`, `NONBLOCK`, `PAGE_FLIP_EVENT` and
  `ALLOW_MODESET`.
- Blob lifetime for modes and gamma LUTs. It never deletes blobs owned
  by the previous master.
- Framebuffer import from dmabuf attributes, using
  `drmModeAddFB2WithModifiers` or its ioctl.
- Page-flip event dispatch: the fd becomes readable, and a callback gets
  the sequence and timestamp.
- Hotplug from the kernel uevent netlink socket, with no libudev.

Keep the pure parts in their own files so they can be tested without
hardware (modular files, per Fred's preference).

**tam-pane adapter (`src/backend/`, new).**

- It implements `wlr_backend_impl`: `start`, `destroy`, `get_drm_fd`,
  `test` and `commit`, where `test` and `commit` must handle several
  outputs together.
- It implements `wlr_output_impl`: `commit`, `test`, `get_gamma_size`,
  `get_primary_formats` and `destroy`.
- It sets `backend->buffer_caps` to DMABUF so that
  `wlr_allocator_autocreate` picks GBM.
- It rejects output state bits it does not support: layers, image
  description, explicit-sync timelines, adaptive sync and tearing. Leave
  those features off.
- It sends `wlr_output_send_frame` after each flip and
  `wlr_output_send_present` with the kernel's timestamp and sequence.
- It translates `wlr_color_transform` LUT 3x1D to `GAMMA_LUT`, which
  night light needs (`src/gamma.c`). Keep `wlr_output_get_gamma_size`
  correct on every output.
- In K3, `set_cursor` returns false, so wlroots draws software cursors.
  Cursor planes come later.
- Keep the journal line `output <name>: modeset WxH@Hz`.
  `msi-mp161-resume-workaround` reads it.

**Assembly in `src/server.c`.** For the tam backend, replace
`wlr_backend_autocreate` with a multi backend made of the tam KMS
backend and `wlr_libinput_backend_create(session)`. The session comes
from `wlr_session_create`, so libseat stays until P6's input step. Get
the GPU fd through the session; check `wlr_session_find_gpus` and
`wlr_session_open_file` in `wlr/backend/session.h`. The renderer and
allocator code stays as it is, including the GPU-reset recovery. Nested
(`wlr_wl_backend`) and headless runs do not change.

**Switch (retired in K5).** `TAM_PANE_BACKEND=wlroots|tam` selected the
backend during K3–K4. In K5 (`0.5.4`), `TAM_PANE_BACKEND=wlroots` and
`WLR_BACKENDS=drm` are rejected with a diagnostic error; DRM sessions
always use the `tam` KMS backend, while nested and headless runs stay on
wlroots backends until P6. Only one GPU is supported: refuse a secondary
GPU with a clear error.

## Milestones

Each milestone ships on its own, with a version bump in the same commit
as the code.

- **K0 Reproduce B14 (before any code) — Done (2026-12-07).**
  - Reproduced on demand on `bosgame-tamlinux` (`tam-pane` `0.4.15`,
    `wlroots0.20` `0.20.2-1`, boot `d881cd6092454ff5910ce8ff8ea84dee`,
    `08:59:24`–`08:59:50` EST).
  - Plain `monitor disable`/`enable` did not rotate CRTCs in wlroots
    0.20; simulated hotplug via `/sys/class/drm/card1-DP-{1,2}/status`
    (`off` → `detect` in reverse order) + `amdgpu` debugfs
    `trigger_hotplug` swapped `DP-1`→`120` and `DP-2`→`114` (leaving
    `HDMI-A-1`→`108`).
  - On VT return from `tty2` to `tty1` with `drm.debug=0x14`: unrotated
    `HDMI-A-1` enabled cleanly, while rotated `DP-1` and `DP-2` both
    failed kernel atomic check with `[CRTC:114:crtc-1] enabled/connectors
    mismatch (1/0)` and `[CRTC:120:crtc-2] enabled/connectors mismatch
    (1/0)` (`drm_atomic_helper_check_modeset() failed: -EINVAL` / `-22`)
    and wlroots `Swapchain for output '...' failed test` / `cannot enable`.
  - Verified recipe and evidence recorded in
    [B14](../bugs/B14-outputs-fail-to-enable-after-vt-switch.md).
- **K1 libtam: read side, solver and request builder — Done (2026-12-07, `libtam` `0.25.0`, `tam-pane` `0.5.0`).**
  - Added `libtam-kms.a` (`include/tam_kms.h`, `src/tam_kms_read.c`,
    `src/tam_kms_solve.c`, `src/tam_kms_req.c`, `man/man3/tam_kms.3`)
    with zero `libdrm` runtime dependency.
  - Pure unit tests (`tests/test_kms.c`, ASan+UBSan) verify the exact B14
    snapshot (kernel `HDMI-A-1`→`108`, `DP-1`→`114`, `DP-2`→`120` vs.
    cached `114`/`120`/`108`), R1/R3 kernel-routing preservation, R2
    whole-device modesets turning off unused lit CRTCs and planes,
    DP-MST connectors appearing and disappearing, connectors with no
    possible CRTC, restricted-CRTC backtracking, `IN_FORMATS` blob
    parsing, fake-ioctl snapshot reads, and per-output page flips.
  - `make kms test-kms test-display check-man`, `check-source.lua headers`,
    and `check-source.lua deps` all pass with zero warnings.
- **K2 libtam: apply side — Done (2026-12-07, `libtam` `0.26.0`, `tam-pane` `0.5.1`).**
  - Added `src/tam_kms_apply.c` (grouped `DRM_IOCTL_MODE_ATOMIC` apply
    with `TEST_ONLY`/`NONBLOCK`/`PAGE_FLIP_EVENT`/`ALLOW_MODESET`,
    owned mode/gamma blob creation/destruction that never deletes
    previous-master blobs, and raw-ioctl DMABUF import via
    `PRIME_FD_TO_HANDLE` + `ADDFB2` with modifiers + `CLOSEFB`/`RMFB`),
    `src/tam_kms_event.c` (non-blocking `DRM_EVENT_FLIP_COMPLETE`
    dispatch), and `src/tam_kms_uevent.c` (kernel-only
    `NETLINK_KOBJECT_UEVENT` hotplug monitor, no `libudev`).
  - `tests/test_kms.c` (7 suites under ASan+UBSan), `check-man`,
    `check-source.lua headers`, and `check-source.lua deps` all pass
    with zero warnings and zero `libdrm`/`libudev` runtime deps.
  - Live `vkms` check on kernel `7.3.5-arch1-1.1`: configfs
    (`create_default_dev=0`) built a 3-CRTC / 3-connector / 3-plane
    topology on the `faux` bus (`possible_crtcs=0x7`). Against live
    `vkms`, `tam_kms_snapshot_read`, `tam_kms_solve_routing`,
    `tam_kms_blob_create_mode`, `tam_kms_fb_import_dmabuf`, and
    `tam_kms_build_modeset` all succeeded. Taking DRM master on the
    `vkms` card returned `EBUSY` while `tam-pane` (`wlroots`) was active
    on `seat0` (wlroots automatically attaches to new DRM cards on
    `seat0`); live atomic apply will be proven on hardware in K4
    without racing the running desktop.
- **K3 tam-pane adapter behind `TAM_PANE_BACKEND=tam` — Done (2026-12-07, `tam-pane` `0.5.2`).**
  - Added `include/tam-pane/backend.h` and modular `src/backend/`
    (`kms_internal.h`, `kms_backend.c`, `kms_output.c`, `kms_state.c`)
    implementing `wlr_backend_impl` and `wlr_output_impl` over
    `libtam-kms.a` (`WLR_BUFFER_CAP_DMABUF`, software cursors, gamma LUT
    translation via `wlr_color_transform_eval`, DPMS, modeset logging
    `output <name>: modeset WxH@Hz`, R1–R8 state machine).
  - Wired `TAM_PANE_BACKEND=wlroots|tam` in `src/server.c` (default
    remains `wlroots`; single-GPU enforcement; nested/headless unchanged).
  - Added `tests/test_kms_backend.c` testing the adapter state machine
    against a fake `tam_kms` (startup, unsupported state rejection,
    multi-output R2 commit + gamma LUT, flip present/frame, R5 pause
    with zero commits, R6 resume restore, R8 queued hotplug, R4 fallback
    ladder, DPMS off).
  - `make test` (including headless and GLES2 visual suites) green.
- **K4 Hardware acceptance on bosgame (Fred runs it) — Done (2026-12-07, `tam-pane` `0.5.3`).**
  - Verified live on `bosgame-tamlinux` (`boot d881cd6092454ff5910ce8ff8ea84dee`,
    `10:43`–`11:32` EST): K0 CRTC-rotation + VT switch, rapid VT
    switches, night light across VT switch, DPMS off + VT switch + DPMS
    on, hotplug while on `tty2`, and S3 suspend/resume + unlock +
    `msi-mp161-resume-workaround` (pass 1) + VT switch.
  - Zero `"Failed to disable CRTC"`, zero swapchain failures, and zero
    `"cannot enable"` lines.
  - Fixed during K4: synchronous `ALLOW_MODESET` commits (`abd2a75`),
    idle present+frame after synchronous modeset (`0e043b3`),
    `wlr_output_finish` in `output_destroy` (`3b57469`), live
    `wlr_output_mode` preservation caught by ASan (`808f7c1`),
    backend-optional commit short-circuit (`1113995`), and deterministic
    `DRM_IOCTL_AUTH_MAGIC` master probe + `wl_event_loop_add_idle`
    resume handoff with zero timers (`eac2501`).
  - On Fred's word (2026-12-07), `tam` is now the default DRM backend
    (`TAM_PANE_BACKEND=wlroots` remains as fallback until K5). B14 and
    Fault L remain open until it holds across resumes over a fair window.
- **K5 Retire the wlroots DRM path — Done (2026-12-07, `tam-pane` `0.5.4`).**
  - Removed the `wlroots` DRM fallback in `src/server.c` (`create_backend`):
    `TAM_PANE_BACKEND=wlroots` and `WLR_BACKENDS` containing `drm` are
    rejected with a clear error; DRM sessions unconditionally use the
    `tam` KMS backend, while nested (`wayland`/`x11`) and `headless` runs
    stay on wlroots backends until P6.
  - Added smoke checks in `tests/smoke-headless.sh` proving
    `TAM_PANE_BACKEND=wlroots`, `WLR_BACKENDS=drm`, and
    `WLR_BACKENDS=drm,libinput` exit non-zero with retirement diagnostics.
  - Updated `arch/dependencies.md`, `ROADMAP.md`, and `work/WHATNOW`.
  - Hardware cursor planes deferred to a separate follow-up; B14 and
    Fault L remain open pending a fair window of resumes.

## Acceptance

- Rules R1 to R8 hold. Each has a test, or a K4 hardware check where a
  test cannot reach it.
- B14 cannot be reproduced by the K0 recipe or by a resume plus VT
  switch on bosgame.
- No "Failed to disable CRTC" lines, and no silent "cannot enable".

## Dependencies

- Adds libtam `tam_kms`.
- Removes the use of wlroots' DRM backend (K5). libdrm stays for now if
  framebuffer import needs it; dropping it is P6's goal, so prefer raw
  ioctls in libtam.
- Keep `arch/dependencies.md` in step.

## Risks

- **Presentation timing.** The flip timestamps and sequence must be
  right, or clients' frame pacing drifts. Compare with the wlroots path
  under `tam-pane`'s stall logging (0.4.15).
- **Driver variety.** Only atomic drivers are supported. Fred's machines
  are AMD; slowhp and toughbook still need checking before their
  default changes.
- **Pulling P6's backend forward** could fix an interface that the later
  libtam session layer must change. Keep `tam_kms` fd-based and
  session-agnostic.
- **Reference code.** wlroots is MIT. Agents may read
  `backend/drm/{drm,atomic,backend}.c` for behaviour. Adapted code
  carries its notice and is recorded in `UPSTREAM.md`.

## Open points (for Fred)

1. **Order (Decided 2026-12-07):** P8 runs as `0.5.x`, before P6's input
   step, with P6's later steps moving back by one minor version each
   (`0.6.x`–`0.8.x`).
2. **Stopgap (Decided 2026-12-07):** No stopgap; after K0 go straight to
   K1.
3. **Out of scope here.** B14's "blank after unlock" phase and the MSI
   workaround's "ok but no modeset" lines are separate observations.
   File them as separate bugs if they recur.
