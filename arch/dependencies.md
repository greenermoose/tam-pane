# Dependency ledger

Every library tam-pane uses is listed here, with why it is needed and which
version removes it. The goal is libc, the kernel's headers, libtam, code
in this repository, Mesa for the GPU, and libinput for physical input
hardware (`arch/principles.md`). Update this file in the same change as
any dependency change.

## Direct dependencies (0.0.1)

`readelf -d build/tam-pane` lists exactly these as NEEDED.

- **libc, libm**
  - **Why:** standard C.
  - **Planned exit:** none; they are the goal.
- **libtam** (static, `$(LIBTAM_PREFIX)/lib/libtam.a`, `$(LIBTAM_PREFIX)/lib/libtam-kms.a`, `$(LIBTAM_PREFIX)/lib/libtam-keymap.a`, `$(LIBTAM_PREFIX)/lib/libtam-session.a`, `$(LIBTAM_PREFIX)/lib/libtam-wire.a`)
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
    since P6 `0.7.55` (see `arch/nested.md`). More of it will be
    used as it grows.
  - **Planned exit:** none; it is the goal.
- **wlroots 0.20**
  - **Why:** buffer, output, and protocol implementations behind the
    transition types (renderer, allocator selection, swapchain, and
    color transforms are own code since P6 `0.7.54`; scene graph
    minus the Xcursor lookup, owned by `tam-pane` since P6
    `0.7.12`). Own headless sole path
    since P6 `0.7.26`; own nested sole path since P6 `0.7.29`.
    Its DRM backend was retired in P8 K5 (`0.5.4`); its libinput backend
    was retired in P6 (`0.6.2`, zero `wlr_libinput_*` symbols); its
    device session (`wlr_session`) was retired in P6 (`0.7.2`, zero
    `wlr_session_*` device-session symbols); its DMABUF/DRM allocator
    path (`TAM_PANE_ALLOCATOR=wlr`) was retired in P6 (`0.7.5`); its
    explicit DRM renderer path (`TAM_PANE_RENDERER=wlr`) was retired in
    P6 (`0.7.8`). DRM sessions unconditionally use `libtam-kms`,
    `tam-pane`'s direct `libinput` backend (`src/backend/input_*.c`),
    `libtam-session.a`, `tam-pane`'s direct Mesa `libgbm` allocator
    (`src/backend/gbm_allocator.c`), and explicit Mesa GLES2 renderer
    selection (`src/backend/gles2_renderer.c`). `tam-pane`'s own
    libc-only Xcursor theme loader (`src/backend/xcursor.c`, P6
    `0.7.9`, sole cursor image path since `0.7.12`, per-output scale
    since `0.7.13`) replaces the retired `wlr_xcursor_manager` lookup
    with zero new linked libraries. Pointer cursor position, device
    aggregation, and image attach are unconditional in
    `src/backend/cursor.c` since P6 `0.7.18` (`wlr_cursor` retired;
    zero `wlr_cursor_*` symbols excluding `wlr_cursor_shape_*`), still
    presented through per-output `wlr_output_cursor`. Scene present is
    unconditional in `src/backend/scene*.c` since P6 `0.7.23`
    (`TAM_PANE_SCENE=wlr` retired), painting anchored `tp_scene_node`
    leaves with night-light / client gamma, freeze snapshots
    (`tp_scene_render_to_swapchain`), and non-normal output transforms
    (since `0.7.22`). Node construction is sole-path `tp_scene_node`
    since `0.7.44` (`TAM_PANE_NODES=wlr` rejected; zero `wlr_scene_*`
    symbols; see `arch/scene.md`). From `0.7.32` leaves get
    `wl_surface` enter/leave, preferred scale, and frame-done;
    `0.7.33` damages old unions on disable and stack reorder;
    default `tam` since `0.7.34`; from `0.7.41` secondary-output
    presentation copies use the surface-leaf copy op; from `0.7.43`
    GLES2 visuals paint primary `tp_tree` clients. Own rectangle and
    output-transform helpers (`include/tam-pane/geom.h`, P6 `0.7.50`)
    replace the last `wlr_box_*`/`wlr_fbox_*`/`wlr_output_transform_*`
    symbols (zero gated in `Makefile` `test-retirement`); the own
    `tp_damage_ring` (`src/backend/scene_damage.c`) is sole-path.
    A direct Mesa EGL/GLES2 renderer
    (`src/backend/egl_*.c`, P6 `0.7.51` opt-in, default since
    `0.7.52` after `bosgame` acceptance, sole path since `0.7.54`
    with `TAM_PANE_RENDERER=tam` rejected; see `arch/renderer.md`)
    implements the renderer/texture/pass interfaces without new
    libraries (Mesa EGL/GLES2 were already direct). The same slice
    retired `wlr_swapchain`, `wlr_color_transform`, and both
    autocreate constructors: own embedded `tp_swapchain`
    (`src/backend/swapchain.c`), own `tp_color_transform` LUTs
    (`src/color_transform.c`), and deterministic allocator selection
    ending in the own SHM allocator (`src/backend/shm_allocator.c`)
    replace them, gated by zero `nm -u` symbols in
    `Makefile` `test-retirement`. Since P6 `0.7.56` the native
    `tp_backend` registry (`src/backend/tp_backend.c`, see
    `arch/backend.md`) replaces `wlr_multi_backend` and
    `wlr_backend_autocreate` (zero `nm -u` symbols, gated in
    `test-retirement`); backend selection is explicit (KMS, headless,
    or nested) with no probing. Wlroots stays linked for buffers,
    outputs, and protocols until 0.8.x.
    Own headless
    test backend (`src/backend/headless.c`, P6 `0.7.24`, default `tam`
    since `0.7.25`, sole path since `0.7.26` with
    `TAM_PANE_HEADLESS=wlr` rejected and zero `wlr_headless_*`
    symbols) is used for all headless sessions. Nested sessions always
    use the own SHM nested backend (`src/backend/nested*.c`, P6
    `0.7.27`, default `tam` since `0.7.28`, sole path since `0.7.29`
    with `TAM_PANE_NESTED=wlr` rejected and zero `wlr_wl_*` symbols).
    Since P6 `0.7.55` the nested backend is a `libtam-wire.a`
    client: `build/tam-pane` no longer links `libwayland-client`
    (`readelf -d`/`nm -u` gated in `test-retirement`); wlroots
    itself still pulls it in transitively until `0.8.16`.
  - **Planned exit:** P6, 0.8.x (Mesa EGL/GLES2 renderer/scene + `libtam-wire.a`).
- **wayland-server**
  - **Why:** the Wayland wire protocol and the event loop.
  - **Planned exit:** P6, 0.8.x (`libtam-wire.a`, unlinked together with `wlroots`).
- **xkbcommon**
  - **Why:** thin `wlr_keyboard` ABI bridge (`xkb_keymap_new_from_string`
    only; zero `xkb_keymap_new_from_names`, `xkb_state_*`, or
    `xkb_keysym_*` symbols since `0.6.5`). All keymaps, keysym tables,
    modifier state, and `XKB_V1` export run on `libtam-keymap.a`.
  - **Planned exit:** P6, 0.8.x (unlinked completely when `wlr_keyboard` goes in 0.8.x).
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

## Build-time only

- **make, a C17 compiler, pkg-config.** Plain Make; no other build system.
- **wayland-scanner** (from wayland) generates protocol headers for the
  still-linked `libwayland-server` / `wlroots` path and reference tables
  for `make check-protocols`.
  - **Planned exit:** P6 `0.8.x`, when `tam-pane` cuts protocols over to
    `libtam-wire.a` stubs from `libtam`'s `tools/gen-wire-protocol`
    (scanner + core `wayland.xml` tables landed in `libtam 0.28.0`).
- **wayland-protocols** supplies the transitional xdg-shell, viewporter,
  and fractional-scale header inputs. Other extension XMLs are pinned
  under `protocols/` as of 0.8.1.
- **libtam source checkout** supplies `tools/gen-wire-protocol.c` and
  the three shared extension XMLs to `make regen-protocols` and
  `make check-protocols`. The installed libtam headers and archives
  suffice for normal builds.

## Pulled in through wlroots (not linked by tam-pane)

Arch's wlroots 0.20 package brings these at run time (seen with `ldd`):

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

`wlroots` and everything it alone pulls in (`pixman`, `libdrm`,
`libseat`, `libvulkan`, `liblcms2`, `libdisplay-info`, `libliftoff`,
`libxcb`, `wayland-client`) go when `wlroots` goes (P6, 0.8.x). Mesa's
`libEGL`, `libGLESv2` and `libgbm`, plus `libinput`, stay permanently.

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
The interop test uses libwayland-client. Only the comparative shell
benchmark links wlroots and libwayland-server for its reference run.

## Output control client (0.8.10)

`tam-pane-output` links libtam-wire statically and has no dependency on
libwayland-client. The native output-control server uses libtam-wire,
tam_loop, and a lazy libc worker for gamma file reads. Interop tests
still use libwayland-client and the benchmark links wlroots as its
reference server. See [wire-output-control.md](wire-output-control.md).

## Native regions (0.8.13)

Pixman remains a direct dependency for transitional wlroots surface,
output and render ABI use. Native wire interop tests link without it.
See [region.md](region.md).

## Native text input and input methods (0.8.12)

The private display uses the existing libtam-wire and libtam-keymap
archives and borrows the seat keymap descriptor. libwayland-client
drives the interop test. The comparative benchmark alone links the
reference IME libraries. See [wire-ime.md](wire-ime.md).
