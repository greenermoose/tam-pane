# P6: Own the stack (0.6.x to 0.8.x)

**Status:** not started (shifted from `0.5.x`–`0.7.x` to `0.6.x`–`0.8.x`
on 2026-12-07 when [P8-kms-backend.md](P8-kms-backend.md) took `0.5.x`
and retired wlroots' DRM backend in `0.5.4`).

## Goal

Reach the dependency goal: libc, the kernel's headers, libtam, code in
this repository, and Mesa for the GPU. Each slice replaces one subsystem
with libtam or tam-pane code and leaves tam-pane working on a
daily-driver system.

## Model: `libtam-kms.a` (reviewed 2026-12-07)

P8's `libtam-kms.a` (`include/tam_kms.h`, `src/tam_kms_*.c`,
`tests/test_kms.c`) and its tam-pane adapter (`src/backend/kms_*.c`)
proved out cleanly on hardware and should serve as the structural model
for P6's remaining platform archives (`libtam-input.a`,
`libtam-session.a`, `libtam-wire.a`):

- **Two-layer boundary.** Put reusable mechanism in a separate
  experimental static archive in `libtam` (outside `libtam.a`'s 1.0
  freeze), fd-based, session-agnostic, compiled with
  `-Wframe-larger-than=4096`, and exposing a self-contained C17/C23
  header with no kernel or DRM header leaks. Pair it with a thin,
  disposable `tam-pane` adapter (`src/backend/`) behind an injectable
  `ops` vtable so the state machine is unit-tested without hardware, and
  only the thin adapter is discarded when wlroots leaves.
- **Data structures and ownership.** Use fixed-capacity value structs
  with no internal pointer graphs, structured `error` payloads (`code`,
  `system_errno`, `object_id`, `message`) with `NULL`-safe error sinks,
  explicit `owned` flags so foreign resources are never destroyed, and
  direct `NETLINK_KOBJECT_UEVENT` (`nl_pid == 0`) hotplug sockets with
  no `libudev`.
- **Algorithms and dual-seam testing.** Isolate pure logic (solvers,
  classifiers, decoders, request builders, wire parsers) in OS-free
  files, expose deterministic `_with(..., ioctl_fn, ctx)` seams on every
  ioctl module, bound kernel-array stabilization and `EINTR` loops while
  sanitizing kernel strings to printable ASCII, and ship in five
  milestones (`*1` pure core, `*2` OS/fd layer, `*3` opt-in adapter +
  fake-ops unit tests, `*4` brief hardware acceptance + default flip,
  `*5` retire old path).

Two caveats in `libtam-kms.a` must **not** be copied into high-frequency
input or wire modules:

1. **Zero steady-state heap allocations.** `tam_kms_apply` and
   `kms_state.c` `calloc` temporary grouping arrays and a 16 KiB request
   struct on every page flip. That is negligible at 60–144 Hz display
   rates, but steady-state event paths for 1,000 Hz pointers
   (`libtam-input.a`) and Wayland wire messages (`libtam-wire.a`) must
   allocate zero heap memory per event or frame.
2. **Large structs vs. 4 KiB stack frames.** `tam_kms_snapshot`
   (~1.2 MiB) and `tam_kms_request` (~16 KiB) exceed the 4 KiB stack
   budget and must be heap- or caller-allocated once at setup. Keep
   per-call stack state well under 4 KiB.

## Versions

- **0.6.x Input (two slices).**
  1. **Evdev input backend (`libtam-input.a` + `src/backend/input_*.c`).**
     Read `/dev/input/event*` directly (`EVIOCSCLOCKID(CLOCK_MONOTONIC)`,
     `EVIOCG*` with a `_with` ioctl test seam), pure capability
     classification (excluding power/sleep-only buttons owned by logind
     while keeping typing keyboards and media/brightness consumer
     controls), pure `SYN_REPORT`/`SYN_DROPPED` decoding (keyboard
     press/release with kernel autorepeat `value == 2` suppressed, mouse
     motion/accel/buttons, hi-res vs. discrete wheel using device
     capability bits and vertical sign negation, bounded MT-B touchpad),
     `tam_rec` device quirks, and `NETLINK_KOBJECT_UEVENT` hotplug.
     Plugs into `wlr_multi_backend` over `wlr_session` (one
     `wlr_device`/fd per evdev node, VT-resume reopen deferred to
     event-loop idle), retiring `wlr_libinput_backend` and `libinput`'s
     runtime `liblua 5.4` plugin hazard.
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

- **0.7.x Session, GBM/EGL renderer, scene graph, and `libtam-wire.a`
  foundation.** Because every `wlr_*` object in `tam-pane` takes
  `libwayland-server` types (`wl_display`, `wl_client`, `wl_resource`,
  `wl_event_loop`), `libwayland-server` cannot be unlinked from
  `tam-pane` before `wlroots` is removed. With KMS outputs (`0.5.x`,
  [P8-kms-backend.md](P8-kms-backend.md)), GLES2 effects (`0.4.x`,
  `src/visuals.c`), and evdev input (`0.6.x`) already owned, `0.7.x`
  replaces `wlroots`'s remaining non-protocol core while building the
  wire layer in `libtam`:
  - **Device session (`libtam-session.a`):** logind `TakeControl`,
    `TakeDevice`/`ReleaseDevice`, and `PauseDevice`/`ResumeDevice` over
    `libtam-dbus.a`, plus VT switching, replacing `wlr_session` and
    `libseat` while keeping `tam_kms` and `tam_input` fd-based.
  - **Allocator, renderer, and scene graph:** direct Mesa `libgbm` +
    `libEGL`/`libGLESv2` DMABUF swapchain allocation and texture import,
    `tam-pane`'s own surface/damage scene graph and XCursor loader, and
    lightweight headless/nested test backends, replacing
    `wlr_allocator`, `wlr_renderer`, `wlr_scene`, `wlr_damage_ring`,
    `wlr_cursor`, and `pixman`.
  - **Wayland wire and XML scanner in `libtam` (`libtam-wire.a`):**
    socket, message framing, object IDs, and `SCM_RIGHTS` fd passing
    exposed to `tam_loop` (seeded from `tam-atom/src/wl/conn.c`), plus
    our own XML protocol scanner generating checked-in C stubs, proven
    with standalone unit and client/server wire tests before `tam-pane`
    cuts over.

- **0.8.x Protocol state machines and final `wlroots` /
  `libwayland-server` / `libxkbcommon` exit.** Port `tam-pane`'s
  classified protocol globals (`arch/protocols.md`, `src/security.c`)
  and main loop (`tam_loop`) from `wlr_*` protocol implementations and
  `libwayland-server` onto our checked-in scanner stubs and
  `libtam-wire.a`. Once the last `wlr_*` protocol and `wlr_keyboard`
  type are removed, unlink `libwlroots-0.20`, `libwayland-server`, and
  `libxkbcommon` together.

Decision (Fred, 2026-11-25): libtam's shared Wayland wire module and
evdev keymaps wait until after Tamlinux 0.7.0. libtam's 0.7 refactor
(libtam `plans/P01-0.7-refactor.md`) covers the core, process, socket
and terminal primitives first.

## Acceptance

- Slices that retire a `wlroots` subsystem while `libwlroots` remains
  linked (such as `0.5.x` KMS or `0.6.x` Slice 1 evdev) remove all
  `wlr_<subsys>_*` undefined symbols (`nm -u build/tam-pane`) and
  runtime paths; milestones that sever a top-level shared library shrink
  `readelf -d build/tam-pane`. Every slice passes the automated suites
  and a working day on hardware without regressions.
- At `0.8.x` the `readelf -d build/tam-pane` `NEEDED` list is `libc`,
  `libm`, and Mesa's `libEGL`, `libGLESv2`, and `libgbm`.

## Dependencies

- Already retired on DRM sessions: `wlroots` DRM backend (`0.5.4`, P8,
  replaced by `libtam-kms.a`).
- Retires, in order: `wlr_libinput_backend` (`libinput` runtime path)
  and runtime XKB compilation (`0.6.x`), `wlr_session` (`libseat`) plus
  `wlr_allocator`/`wlr_renderer`/`wlr_scene` (`pixman`, `libdrm`
  transitive use) (`0.7.x`), then `wlroots` protocols,
  `libwayland-server`, and `libxkbcommon` (`0.8.x`).
- Keep `arch/dependencies.md` in step at every slice.

## Risks

- **Size of the work.** Each slice is a major project, especially
  porting ~28 classified Wayland globals in `0.8.x` without regressing
  `src/security.c`'s global filter or client compatibility. Every slice
  ships on its own so `tam-pane` is never left half-migrated.
- **Hardware coverage.** `libinput` carries years of device quirks.
  Start with the devices on Fred's machines (`bosgame`, `slowhp`,
  `toughbook`) and record every quirk in `tam_rec` data files and
  `arch/`.
- **Third-party client keymaps.** Dropping `libxkbcommon` without
  emitting valid `XKB_V1` text on `wl_keyboard.keymap` breaks typing in
  GTK, Qt, Chromium, Cursor, and Foot; test a real XKB client on every
  keymap layout we ship.

## Open points

- Confirming the `0.7.x` vs. `0.8.x` staging above (retiring non-protocol
  `wlroots` subsystems and landing `libtam-wire.a` + XML scanner in
  `0.7.x`, then cutting protocols and the main loop over to
  `libtam-wire.a` in `0.8.x` so `libwlroots`, `libwayland-server`, and
  `libxkbcommon` drop cleanly).
- Confirming that `libtam` owns `libtam-wire.a` and the compiled keymap
  archive once shared between `tam-pane` and `tam-atom`.
- Session environment/scope ownership (`arch/session-ownership.md`, W54)
  stays separate from `0.7.x`'s device-access session (`libseat`
  replacement).
