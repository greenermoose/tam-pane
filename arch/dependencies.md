# Dependency ledger

Every library tam-pane uses is listed here, with why it is needed and which
version removes it. The goal is libc, the kernel's headers, libtam, code
in this repository, Mesa for the GPU, and libinput for physical input
hardware (`arch/principles.md`). Update this file in the same change as
any dependency change.

## Direct dependencies

`readelf -d build/tam-pane` lists exactly these as NEEDED.

- **libc, libm**
  - **Why:** standard C.
  - **Planned exit:** none; they are the goal.
- **libtam** (static, `$(LIBTAM_PREFIX)/lib/libtam.a`, `$(LIBTAM_PREFIX)/lib/libtam-kms.a`, `$(LIBTAM_PREFIX)/lib/libtam-keymap.a`, `$(LIBTAM_PREFIX)/lib/libtam-session.a`, `$(LIBTAM_PREFIX)/lib/libtam-wire.a`, `$(LIBTAM_PREFIX)/lib/libtam-vte.a`, `$(LIBTAM_PREFIX)/lib/libtam-actions.a`)
  - **Why:** logging (`tam_log_*`), spawning, sockets, parsing, the KMS
    output backend (`tam_kms` via raw kernel ioctls; zero `libdrm` or
    `libudev` runtime dependency, added in P8 `0.5.x`), build-time
    compiled keymaps, keysym tables, modifier state, and `XKB_V1` text
    export (`libtam-keymap.a`, added in P6 `0.6.3`), and the libc-only
    `systemd-logind` device-access session (`libtam-session.a`, added in
    P6 `0.7.0`; zero `libdbus-1`/`libsystemd`/`libseat`/`libudev`
    dependency), and the client-role Wayland wire transport plus
    generated protocol tables (`libtam-wire.a`, core in libtam
    `0.27.0`, scanner in `0.28.0`, xdg-shell/viewporter/
    fractional-scale tables in `0.29.0`) used by the nested backend
    since P6 `0.7.55` (see `arch/nested.md`), the action catalog (libtam-actions.a), and the monospace font
    code for the composer (`libtam-vte.a`, since `0.9.11`). More of it will be
    used as it grows.
  - **Planned exit:** none; it is the goal.
- **libGLESv2, libEGL, libgbm (Mesa)** (`libGLESv2`/`libEGL` direct since 0.4.0; `libgbm` direct since 0.7.3, sole DMABUF/DRM allocator since 0.7.5)
  - **Why:** Mesa GLES2 shaders for our visuals module (`src/visuals.c`:
    rounded corners, rounded borders, and drop shadows), and direct Mesa
    GBM DMABUF buffer allocation (`src/backend/gbm_allocator.c`, sole
    DMABUF/DRM allocator since `0.7.5`) plus explicit Mesa GLES2
    renderer selection (`src/backend/gles2_renderer.c`, sole DRM
    renderer path since `0.7.8`; direct EGL/GLES2 default since
    `0.7.52`).
  - **Planned exit:** none; Mesa is part of the permanent goal.
- **libinput** (direct since 0.6.0; sole DRM input backend since 0.6.2)
  - **Why:** physical input hardware (`src/backend/input_*.c`), replacing
    `wlr_libinput_backend` while preserving touchpad hysteresis, palm
    rejection, disable-while-typing, tap-to-click, and device quirks.
  - **Planned exit:** none; permanent dependency alongside Mesa (decided
    by Fred 2026-12-07).

## Retired from production in 0.8.29

`make test-retirement` (`tests/check-retirement.sh`) fails the build
unless `build/tam-pane` lists exactly libc, libm, libEGL, libGLESv2,
libgbm and libinput as NEEDED, `build/tam-pane-output` lists only libc
and libm, and neither binary defines or imports any `wl_`, `wlr_`,
`pixman_` or `xkb_` symbol or exports a Lua symbol.

- **wlroots 0.20.** Each subsystem was replaced in turn: libinput
  backend (0.6.2), device session (0.7.2), allocator (0.7.5), renderer
  (0.7.8), cursor (0.7.18), scene (0.7.44), backend registry, headless
  and nested backends (0.7.55-0.7.56) and every protocol (0.8.1-0.8.13).
  0.8.29 replaced the last output, buffer, allocator, seat and renderer
  object types with the native platform layer
  ([platform.md](platform.md)).
- **wayland-server.** The private `wl_display` and event loop are gone.
  libtam-wire serves every client and `tam_loop` is the only loop.
- **Pixman.** `tp_region` handles all damage, clips and opaque regions
  ([region.md](region.md)).
- **xkbcommon.** libtam-keymap compiles keymaps and tracks modifiers.

Since D308 step 1 (`0.8.33`, W165) the unit tests link `build/prod/`
objects compiled with `-DTP_NATIVE_PRODUCTION` and need no wlroots
or `wayland-server` packages. Step 2 (`0.8.35`, W165) moved
`test_input_headless` and `test_visuals_gles2` onto `build/prod/`
objects too: their libwayland clients live in separate test TUs
(`test_input_headless_client.c`, `test_visuals_gles2_client.c`) and
no longer use the in-process fixture server. `make test-unit`,
`test-headless` and `test-input` all pass on bosgame with no wlroots
installed. Step 3 (`0.8.36`, W165) replaced the Pixman answers in
`test_region` (bitmap model plus a golden rectangle hash) and the
xkbcommon answers in `test_keymap_bridge` (captured keysym tables
and exporter text hashes in
`tests/test_keymap_bridge_expected.h`) with saved expected results;
neither test links `pixman-1` or `xkbcommon` now. Step 4
(`0.8.37`, W165) made every `bench_wire_*` and `bench_region`
native-only: the wlroots/pixman reference servers are deleted from
the benches and their rules link no wlroots, wayland-server,
pixman or xkbcommon. Step 5 (`0.8.38`, W165) deleted the in-process
wlroots test servers (`server_fixture`, `xdg_output`, the wlroots
subsystem implementations in `src/decoration.c`,
`src/xdg_activation.c`, `src/foreign_toplevel.c`, `src/text_input.c`,
`src/security.c`, `src/shortcuts_inhibit.c`), `include/wlroots-compat/`,
`tests/reference-platform.h`, and resolved every
`TP_NATIVE_PRODUCTION` branch to its native side. The Makefile no
longer asks pkg-config for `wlroots-0.20`, `pixman-1` or
`wayland-server` (`PKGS` is `glesv2 egl gbm libinput`); the full
test battery and every benchmark build and pass on bosgame with
wlroots absent. Since `0.9.15` (W201) every test links the
compositor's objects from one archive, `build/obj/pane.a`, and
`TP_NATIVE_PRODUCTION` is gone from the Makefile.

## Build-time only

- **make, a C17 compiler, pkg-config.** Plain Make; no other build system.
- **Linux DRM UAPI headers** (Arch's `linux-api-headers`) supply DRM
  formats and kernel interface definitions.
- **wayland-scanner** (from wayland) generates headers for the test
  fixtures and reference tables for `make check-protocols` only. The
  production build has not used it since 0.8.28; it uses the checked-in
  `libtam-wire` tables.
- **libwayland-client** drives the interop and headless test clients.
- **libxkbcommon** parses the compositor's exported keymap in the
  headless input client.
- **libdbus** marshals fake logind messages in the session adapter test.
- **Protocol XMLs** for the test clients, including xdg-shell, viewporter,
  and fractional-scale, are pinned under `protocols/`.
- **libtam source checkout** supplies `tools/gen-wire-protocol.c` and
  the three shared extension XMLs to `make regen-protocols` and
  `make check-protocols`. The installed libtam headers and archives
  suffice for normal builds.

## What leaving wlroots removed (historical)

Up to 0.8.28, Arch's wlroots 0.20 package brought these in at run time
(seen with `ldd`):

- **Graphics:** libdrm, pixman, libEGL, libGLESv2, libgbm, libvulkan,
  liblcms2, libdisplay-info, libliftoff.
- **Devices and seat:** libudev, libseat, libinput (with libevdev, mtdev,
  libwacom and, through libinput's plugins, liblua 5.4). `libinput`
  becomes a direct permanent dependency in P6 0.6.x when `tam-pane`
  replaces `wlr_libinput_backend` with its own direct `libinput` backend
  (decided by Fred 2026-12-07); `libseat` goes in 0.7.x.
- **X11 and the client library:** libxcb and several xcb extensions, and
  wayland-client. Arch builds wlroots with XWayland and its X11 and
  Wayland backends.
- **Other libraries:** libsystemd, glib and gudev (through libwacom),
  pcre2 (through glib), libffi, libexpat.

Since 0.8.29 tam-pane no longer needs wlroots or anything only it pulls
in. Mesa's `libEGL`, `libGLESv2` and `libgbm`, plus `libinput`, stay
permanently. Removing the `wlroots0.20` package from a host is a
separate, approved package step; Grow (tam-bud 0.80.3) selects the
compositor's build requirements from the pinned tam-pane revision.

## Dropped from MangoWM's list

- **scenefx:** effects, replaced by our own module in P5.
- **pango and cairo:** title text.
- **cJSON:** IPC text, replaced by a line format in P3.
- **pcre2:** rule matching, replaced by Lua patterns in P2.
- **xcb and xcb-icccm:** XWayland. Offered briefly as opt-in
  `XWAYLAND=1` (0.2.6); retired in 0.7.42 (Fred, 2026-12-08).
- **meson and ninja.**

## Vendored in tree (no external dependency)

- **Lua 5.5.1** (`third_party/lua/`, added in 0.1.0): compiled as a static
  object set with `-fvisibility=hidden` and `-DLUA_USE_POSIX` (no
  `-rdynamic`, no `lua_*` symbols exported to avoid clashing with
  `libinput`'s `liblua 5.4`). Unsafe libraries (`io`, `os`, `package`,
  `debug`) are not compiled or linked. One marked patch in `lstrlib.c`
  (0.1.8) lets the watchdog stop the pattern matcher (`UPSTREAM.md`).

The 0.8.5 native window shell adds no runtime dependency. It uses the
checked-in wire tables and the existing libtam-wire and tam_loop.
The interop test and shell benchmark use libwayland-client.

## Output control client (0.8.10)

`tam-pane-output` links libtam-wire statically and has no dependency on
libwayland-client. The native output-control server uses libtam-wire,
tam_loop, and a lazy libc worker for gamma file reads. Interop tests
and the benchmark use libwayland-client. See
[wire-output-control.md](wire-output-control.md).

## Native regions (0.8.13)

Pixman remained a direct dependency for transitional wlroots surface,
output and render ABI use until 0.8.29. The region tests now use a
bitmap model and saved reference answers. See [region.md](region.md).

## Native text input and input methods (0.8.12)

The private display uses the existing libtam-wire and libtam-keymap
archives and borrows the seat keymap descriptor. libwayland-client
drives the interop test and benchmark. See [wire-ime.md](wire-ime.md).
