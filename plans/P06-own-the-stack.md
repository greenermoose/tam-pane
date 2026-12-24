# P6: Own the stack (0.6.x to 0.8.x)

**Status:** done (closed 2026-12-14 when Fred accepted `0.8.30` on hardware, [W164](../work/W164-0.8.30-hardware-acceptance); earlier: `0.8.14` Done on `dev` after Fred’s acceptance on 2026-12-11; `0.7.59` Done on `dev` after `bosgame` hardware acceptance; `0.6.x` complete; `0.7.0`–`0.7.2` device session `libtam-session.a` done and `wlr_session` retired; `0.7.3`–`0.7.5` direct Mesa `libgbm` DMABUF allocator done and `TAM_PANE_ALLOCATOR=wlr` retired on DMABUF/DRM sessions; `0.7.6`–`0.7.8` direct Mesa GLES2 renderer selection done and `TAM_PANE_RENDERER=wlr` retired; `0.7.9`–`0.7.13` own Xcursor theme loader, GBM CPU mapping, `wlr_xcursor_manager` retirement, and per-output cursor scale done; `0.7.16`–`0.7.18` own `tp_cursor` (experimental, hardware-accepted default `tam`, then `wlr_cursor` retired); `0.7.19`–`0.7.23` scene present (experimental, hardware-accepted default `tam`, gamma/freeze/transform fallbacks, then plain `wlr_scene_output_commit` / `TAM_PANE_SCENE=wlr` retired); `0.7.24`–`0.7.26` own headless test backend (default flipped to `tam`, then `TAM_PANE_HEADLESS=wlr` / `wlr_headless_*` retired); `0.7.27`–`0.7.29` own nested Wayland test backend (experimental, default flipped to `tam`, then `TAM_PANE_NESTED=wlr` / `wlr_wl_*` retired); `0.7.30`–`0.7.33` scene nodes, client cutover, surface protocol, and disable/stack damage (a surface node is a leaf to its parent and a tree only to its own implementation, [arch/scene.md](../arch/scene.md)); `0.7.34` hardware-accepted default flip of `TAM_PANE_NODES` to `tam` (`wlr` still accepted until retirement); `0.7.42` retired opt-in XWayland; `0.7.44` retired `wlr_scene`; `0.7.45` stopped per-motion Xcursor reload; `0.7.46` fixed mouse cursor damage/frame scheduling + per-motion texture thrash + codebase audit fixes (B20–B24); `0.7.49` own per-output cursor compositing and `wlr_output_cursor_*` retired; `0.7.50` own `tp_rect`/`tp_frect`/transform helpers and `wlr_box_*`/`wlr_fbox_*`/`wlr_output_transform_*`/`wlr_damage_ring_*` retired; `libtam-wire.a` core in `libtam 0.27.0` and XML protocol scanner in `libtam 0.28.0`; shifted from `0.5.x`–`0.7.x` to `0.6.x`–`0.8.x`
on 2026-12-07 when P8 (retired in Git) took `0.5.x`
and retired wlroots' DRM backend in `0.5.4`; the `0.8.1`–`0.8.29` milestones are mapped in [ROADMAP.md](../ROADMAP.md)).

## Goal

Reach the dependency goal: libc, the kernel's headers, libtam, code in
this repository, Mesa for the GPU, and `libinput` for physical input
hardware. Each slice replaces one subsystem with libtam or tam-pane code
and leaves tam-pane working on a daily-driver system.

Decision (Fred, 2026-12-07): keep `libinput` permanently alongside Mesa
in the dependency goal rather than rewriting evdev and laptop touchpad
physics in `libtam`. `libinput` has no dependency on `wlroots`,
`libwayland-server`, or `xkbcommon`, keeps a decade-stable C ABI, and
carries 12+ years of touchpad hysteresis, palm rejection,
disable-while-typing, clickpad zones, tap-to-click, and device quirks
across laptops (`slowhp`, `toughbook`, and future targets).

Decisions (Fred, 2026-12-08):
- No X11 apps or XWayland support are needed for Tamlinux; retire
  `XWAYLAND=1` (`src/xwayland.c`) in `0.7.42`.
- Drop legacy `wl_drm` and omit `wp_linux_drm_syncobj_manager_v1` in
  `0.8.3` unless a real client requires explicit sync.
- End the roadmap at the final wlroots unlink and Northern Torch
  closure. The endpoint is `0.8.29` (Fred, 2026-12-12).

## Model: `libtam-kms.a` (reviewed 2026-12-07)

P8's `libtam-kms.a` (`include/tam_kms.h`, `src/tam_kms_*.c`,
`tests/test_kms.c`) and its tam-pane adapter (`src/backend/kms_*.c`)
proved out cleanly on hardware and should serve as the structural model
for P6's remaining platform archives (`libtam-keymap.a`,
`libtam-session.a`, `libtam-wire.a`) and backend adapters:

- **Two-layer boundary.** Put reusable mechanism in a separate
  experimental static archive in `libtam` (outside `libtam.a`'s 1.0
  freeze), fd-based, session-agnostic, compiled with
  `-Wframe-larger-than=4096`, and exposing a self-contained C17/C23
  header with no kernel or DRM header leaks. Pair it with a thin
  `tam-pane` adapter (`src/backend/`) behind an injectable `ops` vtable
  so the state machine is unit-tested without hardware, and only the
  `wlr_*` glue is discarded when wlroots leaves.
- **Data structures and ownership.** Use fixed-capacity value structs
  with no internal pointer graphs, structured `error` payloads (`code`,
  `system_errno`, `object_id`, `message`) with `NULL`-safe error sinks,
  explicit `owned` flags so foreign resources are never destroyed, and
  direct `NETLINK_KOBJECT_UEVENT` (`nl_pid == 0`) hotplug sockets.
- **Algorithms and dual-seam testing.** Isolate pure logic (solvers,
  keymap state machines, request builders, wire parsers) in OS-free
  files, expose deterministic `_with(..., ioctl_fn, ctx)` seams on
  syscall modules, bound stabilization and `EINTR` loops while
  sanitizing external strings to printable ASCII, and ship in small,
  individually testable milestones (`opt-in -> hardware proof ->
  default -> retire old path`).

Two caveats in `libtam-kms.a` must **not** be copied into high-frequency
input or wire modules:

1. **Zero steady-state heap allocations.** `tam_kms_apply` and
   `kms_state.c` `calloc` temporary grouping arrays and a 16 KiB request
   struct on every page flip. That is negligible at 60–144 Hz display
   rates, but steady-state input dispatch and Wayland wire framing
   (`libtam-wire.a`) must allocate zero heap memory per event or
   message.
2. **Large structs vs. 4 KiB stack frames.** `tam_kms_snapshot`
   (~1.2 MiB) and `tam_kms_request` (~16 KiB) exceed the 4 KiB stack
   budget and must be heap- or caller-allocated once at setup. Keep
   per-call stack state well under 4 KiB.

## Versions

- **0.6.x Input and keymaps (two slices).**
  1. **Direct `libinput` backend in `tam-pane` (`src/backend/input_*.c`).**
     Replace `wlr_libinput_backend_create(s->session)` on DRM sessions
     with `tam-pane`'s own direct `libinput` backend (~300 lines, linking
     `libinput` directly): `open_restricted`/`close_restricted` backed
     by `wlr_session_open_file`/`close_file` today (and
     `libtam-session.a` in `0.7.x`), `libinput_path_create_context`
     driven by `/dev/input/event*` scan + `NETLINK_KOBJECT_UEVENT`
     hotplug (or `libinput_udev_create_context`), `libinput_get_fd()` on
     the event loop, `libinput_suspend()`/`libinput_resume()` on VT
     switches (with resume deferred to event-loop idle), direct
     `libinput_device_config_*` touchpad configuration (tap-to-click,
     disable-while-typing, natural scroll), and an injectable
     `tp_input_ops` seam for hardware-free unit tests. Retires
     `wlr_libinput_backend` (`<wlr/backend/libinput.h>` and all
     `wlr_libinput_*` symbols gone).
     - `0.6.0` (Done, 2026-12-07): direct `libinput` linkage, `src/backend/input_{internal.h,backend.c,device.c,uevent.c}`, `tp_input_ops` seam, `TAM_PANE_INPUT=wlr|tam` (default `wlr`), and `tests/test_input_backend.c`.
     - `0.6.1` (Done, 2026-12-07): verified live on `bosgame` (boot `d881cd6092454ff5910ce8ff8ea84dee`, `13:08`–`13:31` EST: typing, modifiers, Meta bindings, Caps Lock chord, mouse/wheel, VT switch; USB hotplug skipped for now; one-off Caps Lock issue filed as `B15`); flipped default DRM input backend to `tam`.
     - `0.6.2` (Done, 2026-12-07): retired `wlr_libinput_backend_create` and removed `<wlr/backend/libinput.h>`, rejected `TAM_PANE_INPUT=wlr`, added `smoke-headless.sh` retirement check, and enforced zero `wlr_libinput_*` symbols via `nm -u build/tam-pane` in `Makefile` `test`.
  2. **Compiled keymaps and modifier state.** Build-time compiled
     keymaps and an XKB-compatible modifier/latch/lock/group state
     machine in `libtam` (aligned with `tam-atom/src/keys/`), replacing
     runtime XKB source parsing. **Client compatibility constraint:**
     unlike `tam-atom` and `tam-last` (which decode raw evdev keycodes),
     standard Wayland clients (GTK, Qt, Chromium, Cursor, Foot) require
     `wl_keyboard.keymap` to deliver a serialized
     `WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1` text keymap over an anonymous
     `memfd`, and `wlroots`'s `wlr_keyboard` hard-codes
     `struct xkb_keymap *` in its ABI. The compiled keymap generator
     must therefore also emit `XKB_V1` text for client `memfd` handoff,
     and `libxkbcommon` stays linked until `wlr_keyboard` is retired.
     - `0.6.3` (Done, 2026-12-07): added experimental `libtam-keymap.a` in `libtam` (`include/tam_keymap.h`, 7 `.layout` tables, `tools/gen-keymap.c`, `src/tam_keymap_{syms,map,state,xkb}.c`, ASan/UBSan `test_keymap`), decoupled `tam-pane` pure modules (`lua_bindings.c`, `chord.c`, `ipc.c`) from `xkbcommon` with zero `xkb_keysym_*` symbols (`nm -u`), wired `TAM_PANE_KEYMAP=xkb|tam` (default `xkb`) in `src/input/keyboard.c`, and added `test_keymap_bridge` cross-checking all 7 layouts + options (`compose:ralt`, `caps:*`, `ctrl:nocaps`, multi-group) against real `libxkbcommon`.
     - `0.6.4` (Done, 2026-12-07): verified live on `bosgame` (boot `d881cd60-9245-4ff5-910c-e8ff8ea84dee`, `16:20`–`16:23` EST) with `TAM_PANE_KEYMAP=tam` and flipped default to `tam`.
     - `0.6.5` (Done, 2026-12-07): retired `xkb_keymap_new_from_names` runtime XKB rule parsing, rejected `TAM_PANE_KEYMAP=xkb`, removed all compositor-side `xkb_state_*`/`xkb_keymap_*` queries from `keyboard.c` and `ipc.c`, and enforced zero `xkb_keysym_*`/`xkb_state_*`/`xkb_keymap_new_from_names` symbols via `nm -u build/tam-pane` in `Makefile` `test`. Only the 4-call `xkb_keymap_new_from_string` `wlr_keyboard` bridge remains until `0.8.x`.

- **0.7.x Session, GBM/EGL renderer, scene graph, and `libtam-wire.a`
  foundation.** Because every `wlr_*` object in `tam-pane` takes
  `libwayland-server` types (`wl_display`, `wl_client`, `wl_resource`,
  `wl_event_loop`), `libwayland-server` cannot be unlinked from
  `tam-pane` before `wlroots` is removed. With KMS outputs (`0.5.x`,
  P8, retired in Git), GLES2 effects (`0.4.x`,
  `src/visuals.c`), and direct `libinput` (`0.6.x`) owned, `0.7.x`
  replaces `wlroots`'s remaining non-protocol core while building the
  wire layer in `libtam`:
  - **Device session (`libtam-session.a`):** logind `TakeControl`,
    `TakeDevice`/`ReleaseDevice`, and `PauseDevice`/`ResumeDevice` over
    a self-contained libc-only D-Bus v1 wire client (Unix socket +
    SASL `EXTERNAL` + `SCM_RIGHTS` fd passing; zero `libdbus-1`,
    `libsystemd`, `libseat`, or `libudev` dependency), plus VT switching
    (`Seat.SwitchTo`), replacing `wlr_session` and `libseat` while
    supplying fds to `libtam-kms.a` and `tam-pane`'s direct `libinput`
    backend.
    - `0.7.0` (Done, 2026-12-07): added experimental `libtam-session.a` in `libtam` (`include/tam_session.h`, `src/tam_session_{dbus,logind,gpu}.c`, ASan/UBSan `test_session` over socketpair mock logind), isolated `wlr_session` behind `tp_session` (`include/tam-pane/session.h`, `src/backend/session.c`) with `TAM_PANE_SESSION=wlr|tam` (default `wlr`), added `test_session_adapter` and `smoke-headless.sh` validation, with zero new `NEEDED` libraries in `readelf -d build/tam-pane`.
    - `0.7.1` (Done, 2026-12-07): verified live on `bosgame` (boot `d881cd60-9245-4ff5-910c-e8ff8ea84dee`, `17:59:56`–`18:00:24` EST, `tam-pane 0.7.0` SHA-256 `9fcc395aff88baffa120f9fa8c9ef710f1fbf83e035df59ed556b933c5981e83`: `seat0` VT 1, all 3 displays, keyboard/pointer, VT switch away/back) with `TAM_PANE_SESSION=tam` and flipped default to `tam`.
    - `0.7.2` (Done, 2026-12-07): retired `wlr_session` from DRM sessions, removed `<wlr/backend/session.h>`, rejected `TAM_PANE_SESSION=wlr`, and enforced zero `wlr_session_*` device-session symbols (excluding `wlr_session_lock_*` protocol symbols) via `nm -u build/tam-pane` in `Makefile` `test`.
  - **Allocator, renderer, and scene graph:** direct Mesa `libgbm` +
    `libEGL`/`libGLESv2` DMABUF swapchain allocation and texture import,
    `tam-pane`'s own surface/damage scene graph and XCursor loader, and
    lightweight headless/nested test backends, replacing
    `wlr_allocator`, `wlr_renderer`, `wlr_scene`, `wlr_damage_ring`,
    `wlr_cursor`, and `pixman`.
    - `0.7.3` (Done, 2026-12-07): linked `libgbm` directly, added `include/tam-pane/allocator.h` and `src/backend/gbm_allocator.c` implementing `wlr_allocator_interface` + `wlr_buffer_impl` with refcounted `tp_gbm_dev` lifetime (GPU-reset safe), strict explicit/linear/invalid modifier rules, and injectable `tp_gbm_ops` seam behind `TAM_PANE_ALLOCATOR=wlr|tam` (default `wlr`), wired `tp_allocator_create()` into `server.c` (init and GPU reset), added `tests/test_gbm_allocator.c` (80 checks, ASan/UBSan clean), `smoke-headless.sh` check #10, and `TAM_PANE_ALLOCATOR=tam` `test_visuals_gles2` verification.
    - `0.7.4` (Done, 2026-12-07): verified live on `bosgame` (boot `d881cd60-9245-4ff5-910c-e8ff8ea84dee`, `20:08:27`–`20:09:12` EST, `tam-pane 0.7.3` SHA-256 `3ded69aaa22ffdc9dfb8cadf49a325be79d84efcc177ddb954bd868fc299d39b`: `allocator: tam gbm (scanout+rendering, backend fd)`, all 3 displays, visuals, VT switch, `init=50.7ms`, `total=588.6ms`) and flipped default to `tam`.
    - `0.7.5` (Done, 2026-12-07): retired `TAM_PANE_ALLOCATOR=wlr` (rejected with diagnostic in `tp_allocator_env_valid()` and `smoke-headless.sh` check #10); DRM and DMABUF sessions unconditionally use `tp_gbm_allocator_create()` (`wlr_allocator_autocreate` retained strictly for non-DMABUF pixman headless tests until `wlr_renderer` is replaced).
    - `0.7.6` (Done, 2026-12-08): added experimental direct Mesa GLES2 renderer selection behind `TAM_PANE_RENDERER=wlr|tam` (default `wlr`): `include/tam-pane/renderer.h` + `src/backend/gles2_renderer.c` with injectable `tp_egl_ops` seam, `tp_renderer_create()` wired into `src/server.c` startup and GPU-reset recovery, `tests/test_egl_renderer.c` (27 checks, ASan/UBSan clean), `smoke-headless.sh` check #11, and `TAM_PANE_RENDERER=tam` `test_visuals_gles2` verification. On DRM sessions `tam` builds `wlr_gles2_renderer_create_with_drm_fd` explicitly; non-DRM (headless/nested test) sessions keep `wlr_renderer_autocreate` until those backends are replaced.
    - `0.7.7` (Done, 2026-12-08): verified live on `bosgame` (boot `d881cd60-9245-4ff5-910c-e8ff8ea84dee`, `20:52:27` EST, `tam-pane 0.7.6` SHA-256 `61d34a1d662cb4963127fcf871971c64cfd9aff7233d5a97290e3eb718c7ba45`: `renderer: tam gles2 (explicit, drm fd)`, all 3 displays `HDMI-A-1`/`DP-1`/`DP-2`, typing, Meta bindings, mouse/wheel, VT switch away/back, `init=50.4ms`, `total=584.9ms`) and flipped default to `tam`.
    - `0.7.8` (Done, 2026-12-08): retired `TAM_PANE_RENDERER=wlr` (rejected with diagnostic in `tp_renderer_env_valid()` and `smoke-headless.sh` check #11); DRM sessions unconditionally use explicit Mesa GLES2 selection (`wlr_renderer_autocreate` retained strictly for non-DRM headless/nested test backends until `wlr_scene`/protocols are replaced). Simplified `Makefile` `test` to a single `test_visuals_gles2` run and cleaned up `~/rend-on.sh` / `~/rend-off.sh`.
  - **Scene-graph-adjacent cursor images:** tam-pane's own Xcursor theme
    loader (`src/backend/xcursor.c`), parsing Xcursor files with libc
    only and uploading the pixels through the compositor allocator into
    the still-shared `wlr_cursor`, first step toward retiring
    `wlr_xcursor_manager` and later `wlr_cursor`.
    - `0.7.9` (Done, 2026-12-08): added experimental loader behind `TAM_PANE_XCURSOR=wlr|tam` (default `wlr`): `include/tam-pane/xcursor.h` + `src/backend/xcursor.c` with pure `tp_xcursor_parse`, theme lookup with injectable `tp_xcursor_ops` seam, `set_cursor_named()` dispatch in `src/input/pointer.c` (all five setters, init, reload), `tests/test_xcursor.c` (65 checks, ASan/UBSan clean, `--dump` fixture), `smoke-headless.sh` check #12 (bogus rejected; `tam` boots headless and logs the fixture load), zero new `NEEDED` libs. Trial fixes the same day: follow `index.theme` `Inherits=` chains (stock `default` is inherits-only to Adwaita; without this the cursor is invisible), and split load vs upload diagnostics. A missing theme only warns; per-output cursor scale landed in `0.7.13`.
    - `0.7.10` (Done, 2026-12-08): CPU mapping on GBM buffers (`begin/end_data_ptr_access` via `gbm_bo_map`/`gbm_bo_unmap`, `bo_map`/`bo_unmap` in the `tp_gbm_ops` seam, single-plane only, nested use refused). The 0.7.9 cursor upload failed on DRM (`cannot map cursor buffer` in the journal) because nothing could write pixels into GBM buffers; headless SHM had masked it. `test_gbm_allocator` 80 -> 96 checks (write/read roundtrip, refusals, multi-plane GPU-only).
    - `0.7.11` (Done, 2026-12-08): hardware acceptance of `TAM_PANE_XCURSOR=tam` on `bosgame` (boot `d881cd60`, `tam xcursor: loaded 'default' 24x24`, startup `total=594.2ms`, no errors; typing, Meta bindings, mouse/wheel, and VT switch confirmed) and default flip to `tam` (`TAM_PANE_XCURSOR=wlr` still accepted until the retirement).
    - `0.7.12` (Done, 2026-12-08): retired `wlr_xcursor_manager` (rejected with diagnostic in `tp_xcursor_env_valid()` and `smoke-headless.sh` check #12); all DRM cursor images come from `src/backend/xcursor.c` (`wlr_cursor` itself stays until the scene-graph slice). Removed the `server.cursor_mgr` field and enforced zero `wlr_xcursor_*` symbols via `nm -u build/tam-pane` in `Makefile` `test`.
    - `0.7.13` (Done, 2026-12-08): per-output cursor scale for the own Xcursor loader. Images load at the theme's best match for `size * max-enabled-output-scale` via pure `tp_xcursor_scaled_size`/`tp_xcursor_hotspot_logical` helpers, upload with the logical hotspot and buffer scale per the `wlr_cursor_set_buffer` contract (one buffer, downscaled on lower-scale outputs), and reload on output add/remove/scale change via `tp_pointer_refresh_cursor()` (no-op during grabs). `test_xcursor` 65 -> 88 checks, ASan/UBSan clean, full `make test` green, zero new `NEEDED` libs.
    - `0.7.16` (Done, 2026-12-08): experimental own pointer cursor behind `TAM_PANE_CURSOR=wlr|tam` (default `wlr`): `include/tam-pane/cursor.h` + `src/backend/cursor.c` with injectable `tp_cursor_ops` seam; `wlr` path thin-wraps `wlr_cursor`; `tam` path owns layout-constrained position, device signal aggregation, and image attach while presenting through per-output `wlr_output_cursor`; production call sites and `tp_xcursor_set_named*` retargeted to `struct tp_cursor *`; `tests/test_cursor.c`, `smoke-headless.sh` check #13.
    - `0.7.17` (Done, 2026-12-08): hardware acceptance of `TAM_PANE_CURSOR=tam` on `bosgame` (boot `d881cd60`, `09:57:36` EST, `tam-pane 0.7.16` SHA-256 `67d7e6744809b8cdb850139d3d1f00e33f89957ae1af5f5fb3a8c6f52f6ce4ad`: `cursor: tam (layout-constrained, output cursors)`, startup `total=607.8ms`, cursor images at scale 1.25) and default flip to `tam` (`TAM_PANE_CURSOR=wlr` still accepted until the retirement).
    - `0.7.18` (Done, 2026-12-08): retired `wlr_cursor` (rejected with diagnostic in `tp_cursor_env_valid()` and `smoke-headless.sh` check #13). Pointer position, device aggregation, and image attach are unconditional in `src/backend/cursor.c`, still presented through per-output `wlr_output_cursor`. Removed the `wlr` branch and enforced zero `wlr_cursor_*` symbols (excluding `wlr_cursor_shape_*`) via `nm -u build/tam-pane` in `Makefile` `test`.
    - `0.7.19` (Done, 2026-12-08): experimental scene present behind `TAM_PANE_SCENE=wlr|tam` (default `wlr`): `include/tam-pane/scene.h` + `src/backend/scene{,_damage,_list}.c` with a growable render list (wlroots-shaped, no hard cap), own damage ring, and plain-frame paint through `wlr_renderer` while node construction stays on `wlr_scene`; gamma/custom swapchain/timer/non-normal transform fall back to `wlr_scene_output_commit`; `tests/test_scene_{damage,list,env}`, `smoke-headless.sh` check #14.
    - `0.7.20` (Done, 2026-12-08): hardware acceptance of `TAM_PANE_SCENE=tam` on `bosgame` (boot `d881cd60`, `11:05:11` EST, `tam-pane 0.7.19` SHA-256 `2beb1ea8421f21dbca7c48140ae87e01593f50e61dfb6b0cc0ffe31a8354d256`: `scene: tam (render list)`, startup `total=621.6ms`) and default flip to `tam` (`TAM_PANE_SCENE=wlr` still accepted until the retirement).
    - `0.7.21` (Done, 2026-12-08): B18 — paint the collected scene list forward (bottom-to-top) so overlay dock applets are not covered by windows/wallpaper.
    - `0.7.22` (Done, 2026-12-08): night-light via `wlr_output_state_set_color_transform` inside `tp_scene_commit_output` (not `opts->color_transform`); freeze snapshot via `tp_scene_render_to_swapchain` without rotating the on-screen damage ring; wlroots-matching logical→buffer transform helpers so non-normal output transforms no longer fall back. `TAM_PANE_SCENE=wlr` still accepted until the retirement.
    - `0.7.23` (Done, 2026-12-08): retired plain `wlr_scene_output_commit` and `TAM_PANE_SCENE=wlr` (rejected with diagnostic in `tp_scene_env_valid()` and `smoke-headless.sh` check #14). Present and freeze always use the tam path; node construction stays on `wlr_scene`. Enforced zero `wlr_scene_output_commit` / `wlr_scene_output_build_state` symbols via `nm -u` in `Makefile` `test`.
    - `0.7.24` (Done, 2026-12-08): experimental own headless test backend behind `TAM_PANE_HEADLESS=wlr|tam` (default `wlr`): `include/tam-pane/headless.h` + `src/backend/headless.c` matching the wlroots 0.20 headless contract (`DATA_PTR|DMABUF|SHM` caps, `HEADLESS-N` naming, 1280×720 defaults via `WLR_HEADLESS_OUTPUTS`, frame-timer present path); `tp_headless_add_output` forwards to `wlr_headless_add_output` on the wlr path; `tests/test_headless_backend`, `smoke-headless.sh` check #15. Nested stays on wlroots; `pixman` waits for `0.8.x`.
    - `0.7.25` (Done, 2026-12-08): default flip to `tam` after automated headless-suite acceptance (`test_headless_backend`, `smoke-headless.sh` check #15 with unset env); unset/`""` now mean `tam`; `TAM_PANE_HEADLESS=wlr` stayed accepted until the retirement.
    - `0.7.26` (Done, 2026-12-08): retired `TAM_PANE_HEADLESS=wlr` (rejected with diagnostic in `tp_headless_env_valid()` and `smoke-headless.sh` check #15). Headless sessions always use `tp_headless_backend_create`; `tp_headless_add_output` no longer forwards to `wlr_headless_add_output`. Enforced zero `wlr_headless_*` symbols via `nm -u` in `Makefile` `test`. Nested stays on wlroots; `pixman` waits for `0.8.x`.
    - `0.7.27` (Done, 2026-12-08): experimental own nested Wayland test backend behind `TAM_PANE_NESTED=wlr|tam` (default `wlr`): `include/tam-pane/nested.h` + `src/backend/nested.c` (SHM-only xdg-toplevel outputs, seat pointer/keyboard bridge, remote-display/surface accessors), call-site wrappers in `monitor.c` / `pointer.c` / `output_power.c`, `tests/test_nested_backend`, `smoke-headless.sh` check #16. Hard acceptance: nested pointer suite under `TAM_PANE_NESTED=tam` at scales 1.0 and 1.25. Default flip and `wlr_wl_*` retirement stay later; `pixman` waits for `0.8.x`.
    - `0.7.28` (Done, 2026-12-08): default flip to `tam` after automated nested-suite acceptance (`test_nested_backend`, `smoke-headless.sh` check #16 with unset env, nested pointer suite at 1.0 and 1.25). Unset/`""` now mean `tam`; `TAM_PANE_NESTED=wlr` stayed accepted until the retirement. `pixman` waits for `0.8.x`.
    - `0.7.29` (Done, 2026-12-08): retired `TAM_PANE_NESTED=wlr` (rejected with diagnostic in `tp_nested_env_valid()` and `smoke-headless.sh` check #16). Nested Wayland sessions always use `tp_nested_backend_create`; remote-display/surface/add-output wrappers no longer forward to `wlr_wl_*`. Enforced zero `wlr_wl_*` symbols via `nm -u` in `Makefile` `test`. Node construction stays on `wlr_scene`; `pixman` waits for `0.8.x`.
    - `0.7.30` (Done, 2026-12-08): scene nodes in `include/tam-pane/scene_node.h` and `src/backend/scene_node.c`. A surface node is a leaf to its parent and a tree only to its own implementation ([arch/scene.md](../arch/scene.md)). `TAM_PANE_NODES` unset, empty, or `wlr` keeps wlroots node construction. `tam` builds the freeze layer, the lock background, and overlay chrome (move outline, drop preview, chord overlay) on our list. Live xdg, subsurface, and layer-surface trees stay `wlr_scene`. `tests/test_scene_node.c` and `smoke-headless.sh` check #17. Hardware acceptance, the default flip, and retirement stay later. `pixman` waits for `0.8.x`.
    - `0.7.31` (Done, 2026-12-08): client cutover onto the surface leaf under `TAM_PANE_NODES=tam`. Live bind syncs subsurface/xdg interiors on commit; hits name the `wlr_surface` and honor input regions; xdg, layer-shell, lock live surfaces, XWayland unmanaged, and IM popups dual-path through `tp_scene_node`; secondary presentation copies are skipped on the tam path until the leaf grows a copy op. Default stays `wlr`. Hardware acceptance, the default flip, and retirement stay later. `pixman` waits for `0.8.x`.
    - `0.7.32` (Done, 2026-12-08): tam-node surface protocol delivery under `TAM_PANE_NODES=tam`. On-screen present syncs `wl_surface` enter/leave and preferred scale for collected leaves; `on_frame` sends frame-done on the pacing output (`tp_scene_surface_outputs_sync` / `tp_scene_nodes_send_frame_done` in `src/backend/scene_node.c`). Headless asserts enter + frame callback. Default stays `wlr`. Hardware acceptance, the default flip, and retirement stay later. `pixman` waits for `0.8.x`.
    - `0.7.33` (Done, 2026-12-08): tam-node disable and stack-reorder damage. `tp_scene_node_set_enabled(false)` damages the old union while the chain is still enabled; `place_above` / `place_below` (and thus raise/lower) damage the moved node's bounds. Fixes Meta+digit Set Mode leaving stale pixels (trial on `bosgame`). `test_scene_node` asserts disable and raise damage callbacks. Default stays `wlr`. Hardware acceptance, the default flip, and retirement stay later. `pixman` waits for `0.8.x`.
    - `0.7.34` (Done, 2026-12-08): hardware acceptance of `TAM_PANE_NODES=tam` on `bosgame` (boot `d881cd60`, `19:06:42` EST, `tam-pane 0.7.33` SHA-256 `2b829dd0…5f2d`: `nodes: tam (freeze, lock, chrome, live clients)`, startup `total=584.7ms`; Meta+digit Set Mode clears old desktops including MSI/DP-2) and default flip to `tam` (unset/`""` mean `tam`; `TAM_PANE_NODES=wlr` stays accepted until retirement). Desktop-selector left `wlr` until the `0.7.41` copy op; `test_visuals_gles2` still keeps `wlr` until the visuals dual-path. `pixman` waits for `0.8.x`.
    - `0.7.35` (Done, 2026-12-08): sync tam-node `wl_surface` enter and preferred scale on enable, move, reparent, and surface bind (not only during first present), matching wlroots `scene_node_update`. Headless asserts enter after arrange without requiring a scheduled frame.
    - `0.7.36` (Done, 2026-12-08): hide until first size configure ack (`await_configure` / `shown_once`); place before enable; hint enter/preferred scale from the window's monitor while still hidden. Stops Chromium painting a small pre-tile buffer in the corner then filling the window.
    - `0.7.37` (Done, 2026-12-08): journal `show: #N …` sequence for first-show order (initial-commit, map, place-configure, hint-scale, configure-acked, enable) and warn if first paint buffer size does not fill the window.
    - `0.7.38` (Done, 2026-12-08): chrome-first show — enable tree/border/empty fill at the tiled size immediately; keep app content deferred until the size configure is acked. Prefer empty correctly sized chrome over a small-then-expand app paint.
    - `0.7.39` (Done, 2026-12-08): `window_fill_color` Lua setting for the empty chrome fill; default remains dark grey (`#1e1e1e` / 0.12). `pixman` waits for `0.8.x`.
    - `0.7.40` (Done, 2026-12-08): frame callbacks for windows whose content waits on the size ack; ack accepts newer serials. Chromium/Cursor small-then-correct-size first paint remains open as B19 (low).
    - `0.7.41` (Done, 2026-12-08): surface-leaf presentation copies under `TAM_PANE_NODES=tam` — secondary outputs mirror the primary tree (source_box + input map); desktop-selector runs on tam without forcing `wlr`. GLES2 visuals and `TAM_PANE_NODES=wlr` retirement stay later. `pixman` waits for `0.8.x`.
    - `0.7.42` (Done, 2026-12-08): retired opt-in XWayland (`src/xwayland.c`, `XWAYLAND=1` / `TP_XWAYLAND`, `xwayland_shell_v1`, `xcb`/`xcb-icccm`); clients are xdg-only; IPC keeps `xwayland=0` and empty `display=` for wire compatibility; `nm -u` rejects `wlr_xwayland_*`.
    - `0.7.43` (Done, 2026-12-08): port GLES2 visuals onto `tp_scene_node` — anchored-root effects dispatch for primary `tp_tree` clients, complete leaf draw (borrowed textures, viewport `source_box` from `wlr_surface_get_buffer_source_box`, fill/popup siblings, panel blur); xdg geometry origin shared across below/main/above; `test_visuals_gles2` on `tam` and `wlr`. `TAM_PANE_NODES=wlr` stays until `0.7.44`.
    - `0.7.44` (Done, 2026-12-08): retired `TAM_PANE_NODES=wlr` and all `wlr_scene_*` (no `s->scene` / `scene_layout` / dual paths; `nm -u` gate; gamma via `wlr_gamma_control_v1_apply`; B12 abandon before output destroy).
    - `0.7.45` (Done, 2026-12-09): stop per-motion Xcursor reload — live named-image short-circuit in `pointer.c` (invalidate on `wl_pointer.set_cursor`), named buffer cache in `xcursor.c`, demote `tam xcursor: loaded` to debug; `test_xcursor` cache coverage.
    - `0.7.46` (Done, 2026-12-09): fix software mouse cursor (`output->events.damage`/`needs_frame`/`commit` in `scene.c`, stop per-motion `wlr_output_cursor_set_buffer` texture re-import & fix hotspot scaling in `cursor.c`, fix `0.7.45` reload/GPU-reset cache bugs), codebase audit bugfixes (B20–B24), and maintainability refactors.
    - `0.7.47` (Done, 2026-12-09): review R3 fixes B25–B36 (input hotplug through the udev monitor, VT-switch ghost devices, damage-ring buffer tracking and GPU-reset repaint, client cursor frame callbacks and enter/leave, nested layer popups, disabled-monitor layers, lock and power, scroll value120, seat-bound activation, IPC limits, window-capture global withdrawn); commit damage from client surface damage, KMS framebuffer cache with one commit per flip, no damage from unchanged setters, `wlr_addon` surface membership with no per-frame allocation; `make test-unit`/`test-retirement`/`test-headless`/`test-input` and `SANITIZE=1`.
    - `0.7.48` (Done, 2026-12-09): own `tp_output_layout` (`include/tam-pane/output_layout.h`, `src/backend/output_layout.c`) mirroring wlroots 0.20 semantics — entry lookup via `wlr_addon`, auto-pack right of the rightmost manual output, globals exposed only with a mode, commit-driven reconfigure — plus own `zxdg_output_manager_v1` (`src/xdg_output.c`, server-header generated from system `wayland-protocols`) on the tp layout; `test_output_layout` (55 checks); zero `wlr_output_layout_*` symbols (`nm -u`). The xdg-output port is interim until the `0.8.4` `libtam-wire.a` cutover.
    - `0.7.49` (Done, 2026-12-09): own per-output cursor compositing in `src/backend/cursor.c` (per-output image, scaled position, hotspot, visibility; whole-box damage on move/image change through the output damage signal; texture cached per output, dropped without destroy across a GPU reset) with paint through `tp_cursor_add_to_render_pass` from `scene.c` and the `visuals.c` pass; `tp_cursor_ops` seam recut (texture/damage/schedule hooks); `test_cursor` extended (49 checks); zero `wlr_output_cursor_*` / `wlr_output_add_software_cursors_to_render_pass` symbols (`nm -u`).
    - `0.7.50` (Done, 2026-12-09): own rectangle/transform helpers in `include/tam-pane/geom.h` (`tp_rect`/`tp_frect` empty/intersection/closest-point/transform, `tp_transform_invert/compose/coords`, `tp_transformed_size`; wlroots 0.20 semantics reimplemented, see UPSTREAM.md) with `test_geom` (71 checks, all eight output transforms); all call sites and the `scene.h`/`cursor.h`/`output_layout.h`/`scene_node.h` APIs speak `tp_rect`/`tp_frect`, converting `wlr_box`/`wlr_fbox` only at xdg-geometry, buffer-source-box, positioner, popup-unconstrain, and `wlr_render_*_options` boundaries; own `tp_damage_ring` sole-path (stray `<wlr/types/wlr_damage_ring.h>` include dropped); zero `wlr_damage_ring_*`/`wlr_box_*`/`wlr_fbox_*`/`wlr_output_transform_*` symbols (`nm -u` gate).
    - `0.7.51` (Landed on `dev`, 2026-12-09; awaiting Fred trial): experimental direct Mesa EGL/GLES2 renderer (`src/backend/egl_{platform,renderer,texture,pass,format}.c`) behind `wlr_renderer_impl`/`wlr_texture_impl`/`wlr_render_pass_impl`, selected by `TAM_PANE_RENDERER=tam-egl` (opt-in; default stayed explicit wlroots GLES2 until 0.7.52): device/GBM/surfaceless EGL platforms, DMABUF EGLImage import, SHM upload textures, refcounted per-buffer texture/FBO cache, immediate rect/texture pass with SHM-target readback on submit (`arch/renderer.md`); shared `tp_renderer_*`/`tp_texture_*` accessors in `visuals.c`/`visuals_anim.c`/tests; empty-current damage-ring early-out; `test_egl_format` (26 checks) + `test_egl_renderer` tam-egl dispatch (36 checks); `test_visuals_gles2` 78/78 on both renderers; also fixed the pre-existing `test_output_layout` ASan leak (undestroyed `wl_display`).
    - `0.7.52` (Done, 2026-12-09): wlroots correctness audit of the direct renderer (B37–B40: teardown lock/GL leaks, bogus render-node construction replaced by sysfs sibling matching, cursor stale-texture read, visuals SHM readback), then hardware acceptance on `bosgame` (boot `d881cd60`, 08:08:55 EST, candidate SHA-256 `ccf6eee3…10678`: `renderer: tam egl (direct Mesa EGL/GLES2)` on AMD Renoir, startup `total=596.1ms`; Fred-confirmed live pass; session journal zero ERROR lines) and default flip (unset/empty `TAM_PANE_RENDERER` selects `tam-egl`; `tam` stays accepted until 0.7.54).
    - `0.7.53` (Done, 2026-12-09): switch-back resume delay fix (B42): a deferred KMS resume (DRM master not yet held after VT switch-back) now retries on a 100 ms event-loop timer until the restore completes, instead of waiting for a coincidental commit or idle event. Later
      milestones were incremented by one on 2026-12-09 to insert this version.
    - `0.7.54` (Done, 2026-12-09): retire `wlr_gles2_*`/`wlr_egl_*`/`wlr_swapchain`/`wlr_color_transform`/`wlr_renderer_autocreate`/`wlr_allocator_autocreate` (`nm -u` zero, gated in `make test-retirement`). Direct EGL renderer unconditional (`TAM_PANE_RENDERER=tam` rejected, accessors ours-only); deterministic allocator selection (GBM on a DMABUF fd, else own memfd SHM allocator in `src/backend/shm_allocator.c`); embedded `tp_swapchain` (`src/backend/swapchain.c`, cursor acquire, test + implicit-modifier retry mirroring wlroots) replaces `wlr_output_configure_primary_swapchain` in scene/visuals commits and capture; `tp_color_transform` (single-allocation 3x1D LUT, bit-exact wlroots eval goldens in `test_color_transform`) carries night-light and client gamma to the KMS backend through the pending-gamma side channel (`tp_backend_set_pending_gamma`), so no `wlr_output_state` color transform is set. Decisions in [arch/renderer.md](../arch/renderer.md). Hardware acceptance on `bosgame` (boot `d881cd60`, 09:43:17 EST, candidate SHA-256 `a252ac07…afa35`, startup `total=604.3ms`; Fred-confirmed live pass; session journal zero ERROR lines).
    - `0.7.55` (Done, 2026-12-09): port nested backend onto `libtam-wire.a` client mode and unlink `libwayland-client.so.0` from `build/tam-pane` (gated in `make test-retirement`). Split into `nested_wire.c` (one-queue dispatch, bounded sync/configure pumps, deferred seat-event ring, pending host-scale), `nested_seat.c` (wl_seat/pointer/keyboard bridge), and `nested.c` (output/buffer lifecycle, host viewporter/fractional-scale ownership; monitor keeps only negotiated values). libtam 0.29.0 adds generated `xdg-shell`/`viewporter`/`fractional-scale-v1` wire tables (`gen-wire-protocol --guard`, four drift-checked pairs; `test_wire_protocol` 386 checks). `test_nested_backend` gains a tam_wire fake-parent session (54 checks, ASan/UBSan clean); smoke check #16 and nested pointer suites at 1.0/1.25 pass against a real libwayland-server host. Decisions in [arch/nested.md](../arch/nested.md). The separate `tam-pane-output` tool completed its libwayland-client retirement in 0.8.10.
    - `0.7.56` (Done, 2026-12-09; hardware-accepted on `bosgame` with `0.7.59`): native `tp_backend` registry (fixed array in `tp_server`, cached DRM fd/caps, direct new-output/new-input callbacks, zero-heap grouped test/commit in registry order) retiring `wlr_multi_backend` and `wlr_backend_autocreate` (`nm -u` zero, gated in `test-retirement` and smoke check 18; backend selection explicit: KMS, headless, or nested, other `WLR_BACKENDS`/`DISPLAY` probing refused); `tp_output` fixed-array mode snapshot with O(1) preferred lookup; `tp_buffer` resolve-once DMABUF/SHM view for EGL/KMS/nested import paths; `tp_input_device` native kind/name snapshots. `test_tp_backend` 71 checks. Decisions in [arch/backend.md](../arch/backend.md).
    - `0.7.57` (Done, 2026-12-09; hardware-accepted on `bosgame` with `0.7.59`): R4 code review (`reviews/R4-code-review-0.7.56.md`) correctness, memory-safety, and atomic-only KMS hardware guards (`tp_backend` child-destroy listener, `nested_wire` roundtrip/dispatch UAF & protocol fixes, `egl_renderer` SHM texture leak & display-reference/context discipline, multi-monitor damage clipping, cursor mixed-DPI/seam/warp/detach fixes, `xdg_output`/`output_layout`/`swapchain`/`color_transform`/`geom` fixes, and `libtam-kms.a` `ADDFB2_MODIFIERS`/`GETPLANE`/`ARGB→XRGB`/`gamma_size`/`EBUSY` resume guards). Decisions in [arch/backend.md](../arch/backend.md).
    - `0.7.58` (Done, 2026-12-09; hardware-accepted on `bosgame` with `0.7.59`): lazy frame-time front-to-back opaque occlusion culling, `BLEND_MODE_NONE` elision, conditional background clear, per-node cached textures, single-pixel buffer rect fast path, damage-ring 20-rect coalescing, `tp_surf_track` pacing cache, and direct EGL/GLES2 GL state cache, static 32-byte unit-quad VBO, closed-form projection, single-call `GL_NV_pack_subimage` SHM readback, collapsed SHM upload, and cached DMABUF fast paths. Decisions in [arch/scene.md](../arch/scene.md) and [arch/renderer.md](../arch/renderer.md).
    - `0.7.59` (Done, 2026-12-09): zero-allocation KMS pageflip (`libtam-kms.a` O(N) stack grouping + reusable `scratch_req`), atomic hardware cursor planes (`kms_state.c`/`kms_output.c`/`cursor.c`), fullscreen direct scanout (`scene.c`) with negative FB poison cache (`kms_state.c`), and backend RAM/CPU trims (single-backend fast path in `tp_backend.c`, 64-mode `tp_output` snapshot preserving preferred mode, O(1) addon buffer cache and compact deferred ring in `nested.c`). Decisions in [arch/backend.md](../arch/backend.md), [arch/scene.md](../arch/scene.md), and [arch/nested.md](../arch/nested.md). Hardware acceptance on `bosgame`: boot `d881cd60-9245-4ff5-910c-e8ff8ea84dee`, session `11:28:56`–`11:30:18` EST, candidate SHA-256 `8c6b2854299c38f90822d4590f6f8fd532381ab36425c87b8240cfe9fe377a2c`, startup `total=606.2ms`, all 3 displays (`HDMI-A-1`/`DP-1`/`DP-2`), `tam-last` + `chromium`, VT switch restored in 91 ms, Fred-confirmed live pass, journal zero ERROR lines.
  - **Wayland wire and XML scanner in `libtam` (`libtam-wire.a`):**
    socket, message framing, object IDs, and `SCM_RIGHTS` fd passing
    exposed to `tam_loop` (seeded from `tam-atom/src/wl/conn.c`), plus
    our own XML protocol scanner generating checked-in C stubs, proven
    with standalone unit and client/server wire tests before `tam-pane`
    cuts over.
    - `libtam 0.27.0` (Done, 2026-12-08): added experimental libc-only
      `libtam-wire.a` core in `libtam` (`include/tam_wire.h`,
      `src/tam_wire_{msg,map,conn,sock}.c`, `man/man3/tam_wire.3`)
      matching libwayland's `wl_map` (`0x00f00000` cap, doubling flat
      arrays, next-or-freed peer `new_id`, zombies/`delete_id`),
      signature-validated marshal/demarshal, `SCM_RIGHTS` fd passing,
      injectable `tam_wire_io_ops` seam, and `tam_loop`-visible fd;
      verified under ASan/UBSan (`test_wire` 656 checks including zero
      steady-state heap allocations, `test_wire_cap` 658 checks,
      `test_wire_interop` 25 checks against real libwayland 1.26). No
      `tam-pane` code change yet (`VERSION` stays `0.7.15`).
    - `libtam 0.28.0` (Done, 2026-12-08): XML protocol scanner
      (`tools/gen-wire-protocol`) generating checked-in
      `tam_wire_interface` tables from pinned `protocols/wayland.xml`
      (23 core interfaces, including regenerated wl_display /
      wl_callback / wl_registry); `test_wire_protocol` 231 checks and
      `make check-wire-protocol` drift gate. No `tam-pane` code change
      (`VERSION` stays `0.7.15`). Next: remaining scene graph; extension
      protocol XML stubs as needed for `0.8.x`.
    - Note on `pixman`: `pixman` cannot be unlinked until `0.8.x`
      because `wlroots`'s public headers and types embed
      `pixman_region32_t`.

- **0.8.x Protocol state machines, `tp_region`, and final `wlroots` /
  `libwayland-server` / `libxkbcommon` / `libpixman-1` exit (`0.8.1`–`0.8.29`;
  full per-version checklist in [ROADMAP.md](../ROADMAP.md)).** Generate
  checked-in `tam_wire_interface` tables for the extension protocol ports
  (`0.8.1`, done on `dev`; see [arch/protocols.md](../arch/protocols.md)
  and `make check-protocols`),
  build the native `libtam-wire.a` + `tam_loop` server core
  (`0.8.2`, done on `dev`; see [arch/wire-server.md](../arch/wire-server.md)
  and `make test-wire-server`), add native buffers, surfaces, and
  presentation (`0.8.3`, done on `dev`; see
  [arch/wire-surfaces.md](../arch/wire-surfaces.md)), add native output and
  seat (`0.8.4`, done on `dev`; see
  [arch/wire-output-seat.md](../arch/wire-output-seat.md) and
  `make bench-wire-seat`), add native window shell
  (`0.8.5`, done on `dev`; see [arch/wire-window-shell.md](../arch/wire-window-shell.md)
  and `make bench-wire-shell`), add native layer-shell
  (`0.8.6`, done on `dev`; see [arch/wire-layer-shell.md](../arch/wire-layer-shell.md)
  and `make bench-wire-layer`), add native clipboard and drag-and-drop
  (`0.8.7`, done on `dev`; see [arch/wire-data-device.md](../arch/wire-data-device.md)
  and `make bench-wire-data`), add the native desktop shell
  (`0.8.8`, done on `dev`; see [arch/wire-desktop-shell.md](../arch/wire-desktop-shell.md)
  and `make bench-wire-desktop`), add native session lock, idle, and shortcut
  inhibition (`0.8.9`, done on `dev`; see [arch/wire-lock-idle.md](../arch/wire-lock-idle.md)
  and `make bench-wire-lock-idle`), add native output management, power,
  and gamma (`0.8.10`, done on `dev`; see
  [arch/wire-output-control.md](../arch/wire-output-control.md)), add
  native SHM and DMA-BUF capture (`0.8.11`, done in Develop; see [arch/wire-capture.md](../arch/wire-capture.md)),
  add native text input and input method (`0.8.12`, done in Develop;
  see [arch/wire-ime.md](../arch/wire-ime.md)). The native server drops
  legacy `wl_drm` and defers `wp_linux_drm_syncobj_manager_v1` until a
  client requires explicit sync. Native region algebra (`0.8.13`, done in Develop) now serves the wire
  server, scene damage, occlusion and EGL clips. See
  [arch/region.md](../arch/region.md). The
  [cutover milestones](../ROADMAP.md#native-compositor-cutover) cover
  dispatch and scene-buffer groundwork (`0.8.14`, automated checks passed and
  [accepted by Fred](../work/W147-0.8.14-acceptance)), then native role and
  subsurface scene integration (`0.8.15`, in Develop). Native outputs
  and seat routing are integrated on the private connection (`0.8.16`,
  in Develop). Presentation, lock, idle, and shortcut inhibition follow
  on the same private connection (0.8.17, in Develop). Native clipboard,
  primary selection, data control, and drag-and-drop connect on that
  private seat (`0.8.18`, in Develop). Native foreign-toplevel and
  workspace protocols connect to compositor state (`0.8.19`, in Develop).
  Native output management, power, and gamma connect to backend state
  (`0.8.20`, in Develop). Native output and window capture connect to the
  renderer on the private connection (`0.8.21`, in Develop). Native text
  input, candidate popups, and keyboard grabs connect on that same
  connection (`0.8.22`, in Develop).
  The public socket uses the native server and managed windows in `0.8.23`
  (in Develop). [Headless presentation passes against 0.8.13](../perf/PR18-milestone-0.8.23.md).
  In `0.8.24`, production has stopped dispatching the legacy loop, uses
  native keyboard state and frame damage, begins and submits EGL passes
  on the native path, and keeps legacy protocol managers out of the
  production binary. [Headless presentation passes against 0.8.13](../perf/PR20-native-adapters.md).
  Type-level output, buffer, seat, and renderer shells remain linked
  until unlink. The `0.8.25` build fixes dock popup, focus, and redraw
  regressions found on hardware. Fred reported that VT switching,
  lock, and suspend work on `0.8.26`. The `0.8.27` Develop build
  carries the same compositor code into the
  [hardware acceptance milestone](../work/W161-0.8.27-hardware-acceptance).
  In `0.8.28`, the production build drops the scanner and direct ELF
  links to Pixman and libxkbcommon. `0.8.29` finished the unlink in
  Develop (2026-12-12): the production binary links only libc, libm,
  libEGL, libGLESv2, libgbm and libinput, enforced by
  `make test-retirement`. Fred accepted `0.8.30`, which carries the 0.8.29
  compositor plus the B50 fix, on hardware on 2026-12-14, closing P6.

Decision (Fred, 2026-11-25): libtam's shared Wayland wire module and
evdev keymaps wait until after Tamlinux 0.7.0. libtam's 0.7 refactor
(libtam `plans/P01-0.7-refactor.md`) covers the core, process, socket
and terminal primitives first.

## Speed slice

This phase is closed. SP06 is follow-up work on its scene, and belongs to
the speed slices in
[tam-atom P06](https://github.com/greenermoose/tam-atom/blob/dev/plans/P06-drawing-and-motion.md#speed-slices).

### SP06 — Update part of a window at any scale (0.8.56)

- **Status:** todo
- **Who:** agent
- **Needs:** SP05 in tam-atom
- **Claim:** src/backend/scene_node.c, src/wire/, tests/, perf/, arch/
- **Do:** `changed_pixels()` gives up when the buffer and the window differ
  in size, so at 1.25 times scale every small change copies and uploads the
  whole window. Use the buffer damage directly when the whole buffer is
  shown without a transform. Keep the full copy for every other case.
- **Check:** make test. Compare partial and full updates at 1, 1.25 and 2
  times scale, with two commits before one frame and after a renderer reset.
- **Done when:** The pixels match and the copied and uploaded bytes are
  recorded in `perf/`. Then Fred tries scrolling in tam-keys and the dock
  menus.

### Measure input stalls during first paint

- **Status:** done 2026-12-24. The delay was blending into display memory,
  fixed in 0.8.54 ([W186](../work/W186-draw-in-ordinary-memory)). Time from
  a key press to the screen was not measured.
- **Who:** Agent measures off screen, then Fred checks the physical panel.
- **Needs:** A reproducible local browser page and matching renderer,
  compositor, browser, and viewport per comparison.
- **Claim:** Name the exact files used for the temporary trace and the
  performance record in `perf/`.
- **Do:** Compare cold browser launch, a new window in the running browser
  and the same window after it settles. Include a native window as a control.
  Time configure and ack, buffer import and upload, drawing, submission and
  confirmed presentation. Measure synthetic input delivery and the first
  frame that contains its visible effect.
- **Check:** Three repeats per condition with an accelerated comparison.
  Compare the first presented buffer and window size with B19. Check
  frame callbacks while content waits, as established in B50.
- **Done when:** The record identifies the dominant delay or states which
  symptom could not be reproduced. Use the evidence to propose one
  focused optimization in the component that owns the delay.

## Acceptance

- Slices that retire a `wlroots` subsystem while `libwlroots` remains
  linked (such as `0.5.x` KMS or `0.6.x` Slice 1 direct `libinput`)
  remove all `wlr_<subsys>_*` undefined symbols (`nm -u build/tam-pane`)
  and runtime paths; milestones that sever a top-level shared library
  shrink `readelf -d build/tam-pane`. Every slice passes the automated
  suites. The first hardware trial on `0.8.24` found regressions fixed
  in `0.8.25`. The integrated build gets the full working day on
  hardware at `0.8.27` before P6 closes in `0.8.29`.
- At P6 closure in `0.8.29`, the `readelf -d build/tam-pane` `NEEDED`
  list is `libc`, `libm`, Mesa's `libEGL`, `libGLESv2`, and `libgbm`,
  and `libinput`.

## Dependencies

- Already retired on DRM sessions: `wlroots` DRM backend (`0.5.4`, P8,
  replaced by `libtam-kms.a`).
- Permanent external hardware libraries: Mesa (`libEGL`, `libGLESv2`,
  `libgbm`) for GPUs and `libinput` for physical input devices (decided
  2026-12-07). Because Arch's `libinput` links `liblua 5.4`, `tam-pane`
  permanently compiles its vendored Lua 5.5 with `-fvisibility=hidden`,
  no `-rdynamic`, and zero exported `lua_*` symbols.
- Retires, in order: `wlr_libinput_backend` and runtime XKB compilation
  (`0.6.x`), `wlr_session` (`libseat`) plus
  `wlr_allocator`/`wlr_renderer`/`wlr_scene` (`pixman`, `libdrm`
  transitive use) (`0.7.x`), then `wlroots` protocols,
  `libwayland-server`, and `libxkbcommon` (`0.8.x`).
- Keep `arch/dependencies.md` in step at every slice.

## Risks

- **Size of the work.** Each slice is a major project, especially
  porting ~28 classified Wayland globals in `0.8.x` without regressing
  `src/security.c`'s global filter or client compatibility. Every slice
  ships on its own so `tam-pane` is never left half-migrated.
- **Third-party client keymaps.** Dropping `libxkbcommon` without
  emitting valid `XKB_V1` text on `wl_keyboard.keymap` breaks typing in
  GTK, Qt, Chromium, Cursor, and Foot; test a real XKB client on every
  keymap layout we ship.

## Open points

- Closed (Fred, 2026-12-08): `0.7.42`–`0.8.16` staging confirmed and
  mapped in [ROADMAP.md](../ROADMAP.md); no X11/XWayland needed; drop
  legacy `wl_drm` and omit `wp_linux_drm_syncobj_manager_v1` unless a
  real client requires explicit sync. The final unlink is mapped to
  `0.8.29`.
- Closed (Fred, 2026-12-08): `libtam` owns `libtam-wire.a` as an
  experimental archive; `tam-atom` migrates later.
- Session environment/scope ownership (`arch/session-ownership.md`, W54)
  stays separate from `0.7.x`'s device-access session (`libseat`
  replacement).
