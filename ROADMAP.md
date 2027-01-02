# tam-pane roadmap

`tam-pane` is Tamlinux's tiling Wayland compositor with Lua configuration,
written in C17 on top of `libtam`.

- **Current version:** `0.9.40` (branch `dev`). Reads screen captures and sampled pixels from the rendered framebuffer on virtual GPUs. Allows one initial pointer placement per focused window. Opens the frame of a program as soon as it is launched, with a message when the program is slow. Shows the subdued Large Tamlinux tree (tamarack) from `tamlinux/ASCII-ART` as built-in backdrop wallpaper on every enabled monitor below all windows and layer-shell `BACKGROUND` surfaces (configurable via `wallpaper_builtin`, default `true`). A dragged window lands where the indicator shows it (B61). The composer stays open when the mouse moves, PrtSc photographs it, and its text uses a real font. An applet's panel keeps the keyboard until you turn to something else. Meta+left drag moves the dock between the top and bottom edges. Meta+number focuses the actual tag in Set Mode. Mirror Mode shows one arrangement on every display (B58). Shows and runs keyboard sequences in the one-handed composer (KB13). Loads system, local data, and user keyboard action files through `libtam-actions` on start and reload, integrates enabled `desktop`/`editor` chords into bindings and the one-handed composer menu, exposes `actions` (with SHA-256 hash and Lua-binding conflict reports) and `run-action <id> [0xID]` over IPC, and preserves the last good action set on bad edits (KB09, D329). Direct UTF-8 macro insertion over IPC (`insert-text WINDOW-ID LENGTH`) delivers text to the focused `zwp_text_input_v3` editor in ≤4,000-byte UTF-8 pieces with pre-flight lock, focus, editor, sensitivity, composition, and terminal-multiline checks (KB04, D329). A macro runs from a chord built one key at a time as well as held or from the menu (B56). A held release macro is dropped if focus moves before the key is released. Without a usable graphics card, drawing happens in ordinary memory and only the changed parts are copied to the display. Presentation feedback no longer forces a full-window repaint. A pointer image of any size no longer disconnects the program that sent it (B55). Pointer moves and frames never wait for the display: the newest pointer position goes out when the display is ready. The pointer image is always 64x64 or a larger square, so a GeForce 9400M can draw it in hardware. Guards optional `DRM_FORMAT_BGR161616{,F}` formats for older `libdrm` headers (Void Linux). Copy works while an input method is running (B54). Caps Lock, a mark and a letter type an accented letter. Active input methods can return unconsumed keys to the focused editor. GTK file choosers stay open on sidebar hover (B53). Output controls build on musl. [Connected-display GPU selection](work/W168-dual-gpu-selection) passed the dual-GPU Mac trial. Tamlinux 0.8.5 through 0.8.7 carry 0.8.41. Tamlinux 0.8.8 Test previously carried 0.8.42. Tamlinux 0.8.9 Test carries 0.8.47.
- **Progress:** All phases retired (PH01–PH07; PH08 superseded). PH07 (P06) closed on 2026-12-14 when Fred accepted `0.8.30` on hardware ([W164](work/W164-0.8.30-hardware-acceptance)).
- **Versioning:** Semantic versioning; during 0.x, minor marks a phase and
  patch marks milestones or fixes within it.

## Phase summary

| Phase | Versions | Goal | Plan | Status |
| --- | --- | --- | --- | --- |
| **PH01** | 0.0.x | Foundation: headless/nested compositor, tags, dwindle tiling, layer-shell, multi-monitor | Retired (in Git) | Done |
| **PH02** | 0.1.x | Embedded Lua 5.5 config, bindings, hooks, window rules, live reload, and R1 hardening | Retired (in Git) | Done (2026-11-22) |
| **PH03** | 0.2.x | Daily-driver parity: shell/capture/text protocols, IPC, layouts, chords, monitor/input polish | Retired (in Git) | Done (2026-11-26) |
| **PH04** | 0.3.x | Dogfood in Tamlinux 0.7 (Quickshell and Hyprland fallback later retired under D287) | Retired (in Git) | Done / superseded (D287) |
| **PH05** | 0.4.x | Own GLES visuals on Mesa: borders, rounded corners, shadows, blur, animations | Retired (in Git) | Done (2026-11-28) |
| **PH06** | 0.5.x | Own the KMS output backend through wlroots' backend interface; permanently fixes B14 | Retired (in Git) | Done (2026-12-07; `0.5.4`) |
| **PH07** | 0.6.x–0.8.x | Own the stack: replace wlroots, libwayland-server, libwayland-client, libxkbcommon, and pixman via `libtam` + Mesa + direct `libinput` | [P06-own-the-stack.md](plans/P06-own-the-stack.md) | Done (2026-12-14; `0.8.30` hardware-accepted) |
| **PH08** | 1.0.0 | Retire Hyprland; `tam-pane` becomes Tamlinux's sole compositor | Retired (in Git) | Superseded (Hyprland retired, D287) |
| **PH09** | 0.8.48–0.9.x | Keyboard actions: one macro by every route, direct text, action files, sequences | [P09-composer.md](plans/P09-composer.md) | In progress |

## Decided

Fred decided these on 2026-11-17:

- `tam-pane` is developed while the workstation runs Tamlinux 0.6.x on
  Hyprland.
- Dogfooding starts with Tamlinux 0.7.x, using `tam-pane` 0.3.x.
- This replaces the earlier plan to move Tamlinux 0.7 to Sway.
- Removing dependencies (Phase P6) continues while `tam-pane` is in daily
  use.

Fred decided these on 2026-12-07 and 2026-12-08:

- Keep `libinput` permanently alongside Mesa (`libEGL`, `libGLESv2`,
  `libgbm`) in the dependency goal (2026-12-07).
- No X11 apps or XWayland support are needed for Tamlinux; retire
  `XWAYLAND=1` in `0.7.42` (2026-12-08).
- Drop legacy `wl_drm` and omit `wp_linux_drm_syncobj_manager_v1` in
  `0.8.3` unless a real client requires explicit sync (2026-12-08).
- End this roadmap when wlroots is retired and Northern Torch closes
  (2026-12-08). The endpoint is `0.8.29` (2026-12-12).

Fred decided this on 2026-12-14 (D308):

- wlroots is no longer a basis for comparison. Performance work compares
  each new version against the current `tam-pane`, `tam-atom` and other
  graphical-stack components. After Fred accepts `0.8.29` on hardware:
  1. Rebuild the tests that compile production code against
     `tests/reference-platform.h` on `build/prod/` objects.
     (Done in `0.8.33`, W165; `test_scene_surface` followed in
     `0.8.34` on the native buffer/wire bind.)
  2. Do the same for `test_input_headless` and `test_visuals_gles2`.
     (Done in `0.8.35`, W165: libwayland clients split into their
     own test TUs; the in-process fixture server is no longer used
     by these tests.)
  3. Replace the pixman and xkbcommon reference answers in `test_region`
     and `test_keymap_bridge` with saved expected results.
     (Done in `0.8.36`, W165: golden rectangle hash plus bitmap model
     for regions; captured keysym tables and exporter hashes for
     keymaps. Neither test links pixman or xkbcommon now.)
  4. Make `bench_wire_*` and `bench_region` native-only.
     (Done in `0.8.37`, W165: the wlroots/pixman reference servers
     are gone from every bench; each reports native numbers only.
     `bench_wire_capture` was already native from step 1.)
  5. Delete the in-process wlroots test servers, the wlroots
     compatibility headers and the `#ifndef TP_NATIVE_PRODUCTION`
     branches.
     (Done in `0.8.38`, W165: fixture servers and the wlroots-era
     subsystem implementations deleted, all production branches
     resolved to the native side, `include/wlroots-compat/` and
     `tests/reference-platform.h` gone. `bench_wire_capture` also
     converted to native-only here.)

  The build then stops asking for `wlroots-0.20`, `pixman-1` and
  `wayland-server`. (Done: `PKGS` is `glesv2 egl gbm libinput`;
  no Makefile rule requests the three packages, and the full
  battery builds and passes on bosgame with wlroots absent.)

## Phases and milestones

### Phase PH01: Foundation (0.0.x) — Retired (in Git)

| Version | Milestone | Status |
| --- | --- | --- |
| **0.0.1** | Plain Make build, headless backend, client mapping, tag and dwindle unit tests | Done |
| **0.0.2** | First nested run under Hyprland: focus, keyboard, pointer, compiled-in Meta bindings | Done |
| **0.0.3** | Interactive tags: view, toggle, move window to tag, previous view | Done |
| **0.0.4** | Dynamic dwindle tiling, keyboard/mouse resize, floating windows, fullscreen | Done |
| **0.0.5** | `layer-shell` and multiple monitors (Quickshell bar and cross-monitor moves) | Done |

### Phase PH02: Lua and R1 hardening (0.1.x) — Retired (in Git)

| Version | Milestone | Status |
| --- | --- | --- |
| **0.1.0** | In-tree Lua 5.5, `~/.config/tam-pane/init.lua` settings, instruction budget guard | Done |
| **0.1.1** | Key bindings and dispatchers from Lua (compiled-in table removed) | Done |
| **0.1.2** | Event hooks: window open/close/focus, tag change, monitor add/remove | Done |
| **0.1.3** | Window rules matching app id and title for tags, floating, size, and monitor | Done |
| **0.1.4** | Live config reload with error reporting and last-good config preservation | Done |
| **0.1.5–0.1.19** | Review R1 hardening (`reviews/R1-code-review-0.1.4.md`): B1–B9 fixes, privileged-protocol filter, explicit focused window | Done (2026-11-22) |

### Phase PH03: Daily-driver parity (0.2.x) — Retired (in Git)

| Version | Milestone | Status |
| --- | --- | --- |
| **0.2.0** | Shell protocols: foreign-toplevel, ext-workspace, session-lock, idle notify/inhibit, output power | Done (2026-11-22) |
| **0.2.1** | Screens and capture: screencopy, image-copy, output management, gamma, fractional scale, cursor-shape | Done (2026-11-22) |
| **0.2.2** | Text and activation: text-input, input-method, xdg-activation, primary selection, decorations | Done (2026-11-22) |
| **0.2.3** | IPC socket, `tam-pane msg` client, and `SIGHUP` shutdown | Done (2026-11-22) |
| **0.2.4** | Deferred per-monitor arrange on idle (R1 finding 15) | Done (2026-11-23) |
| **0.2.5** | Master-stack, scroller, monocle layouts, and scratchpad | Done (2026-11-23) |
| **0.2.6** | Opt-in XWayland behind `XWAYLAND=1` (default `XWAYLAND=0`, zero-`xcb`) | Done (2026-11-23) |
| **0.2.7** | One-handed chord composer/overlay, shell IPC queries, DPMS/app/keyboard dispatches and events | Done (2026-11-25) |
| **0.2.8** | Monitor, XKB, include, mouse/keycode/release bind, `send_key`, and capture support | Done (2026-11-26) |
| **0.2.9** | Start programs and serve IPC through `libtam` | Done (2026-11-26) |
| **0.2.10** | Recover from GPU renderer loss (R1 finding 11) | Done (2026-11-26) |
| **0.2.11** | Draw focused window border and launch configured locker | Done (2026-11-26) |
| **0.2.12** | Log per-phase startup timings and explicit keyboard chords with exact modifiers | Done (2026-11-26) |
| **0.2.13** | Restore monitor configuration after suspend (B10) | Done (2026-11-26) |
| **0.2.14** | Dispatch monitor mode and log every modeset | Done (2026-11-26) |
| **0.2.15** | Pointer focus, cross-display drag, and guarded macro paste | Done (2026-11-26) |
| **0.2.16** | `lock_state`/events, DPMS-while-locked, native gamma LUTs, screen freeze, and pixel sampling | Done (2026-11-27) |
| **0.2.17** | Monitor enable/disable, `devices` IPC, window pinning/targeting/pop geometry, and themeable focused/unfocused borders | Done (2026-11-27) |

### Phase PH04: Dogfood in Tamlinux 0.7 (0.3.x) — Retired (in Git)

| Version | Milestone | Status |
| --- | --- | --- |
| **0.3.0** | P4 dogfood baseline & R1-17 hardening (keyboard grouping, full Lua pattern validation, UTF-8 truncation, async nested scale, NULL checks); packaged with login session entry in Tamlinux 0.7 | Done (2026-11-27) |
| **0.3.1** | Replaced by native `tam-dock` over `tam-pane` IPC (Quickshell and Hyprland fallback retired under D287; `tam-pane` in daily Run across `bosgame`, `slowhp`, `toughbook`) | Done / superseded (D287) |

### Phase PH05: Visuals (0.4.x) — Retired (in Git)

| Version | Milestone | Status |
| --- | --- | --- |
| **0.4.0** | Own Mesa GLES2 visuals module (`src/visuals.c`): rounded corners, rounded borders, and analytical SDF drop shadows (plain scene path when off, zero idle frames; scene-rect borders already landed in `0.2.11`/`0.2.17`) | Done (2026-11-27) |
| **0.4.1** | Keep release-bound shortcut keys out of client input (B11) | Fix available |
| **0.4.2** | Confirm or cancel one-hand chords with the opening key | Fix available |
| **0.4.3** | Dual-Kawase blur behind transparent windows and panels, with `wlr_damage_ring` damage tracking | Done (2026-11-27) |
| **0.4.4** | Animations for open, close, move, and tag change, driven by the frame clock and off by default on battery | Done (2026-11-28) |
| **0.4.5** | Release a Meta-dragged tiled window over another tiled window to split that window's tile (W52) | Done (2026-11-28; Fred accepted live) |
| **0.4.6** | Dogfood follow-ups from 0.7.8: shortcut inhibition for focused clients and `tp.focused_window()` for terminal-aware bindings (W53) | Landed on `dev` (2026-11-28) |
| **0.4.7** | Correct nested Wayland pointer mapping at fractional scale (W55) | On dev |
| **0.4.8** | Route keyboard focus to grabbing layer popups and restore it on dismissal (W56) | On dev |
| **0.4.11** | Remove a monitor without aborting: take its scene output and layout place away before moving its windows (B12, W66) | On dev |
| **0.4.12** | Configurable native idle blanking, input wake and suspend | Implemented |

### Phase PH06: Own the KMS output backend (0.5.x) — Retired (in Git)

| Version | Milestone | Status |
| --- | --- | --- |
| **0.5.0** | K1: `libtam-kms.a` read side, pure routing solver, and whole-device atomic request builder | Done (2026-12-07) |
| **0.5.1** | K2: `libtam-kms.a` atomic apply, blob lifetime, raw-ioctl DMABUF import, flip events, and netlink hotplug | Done (2026-12-07) |
| **0.5.2** | K3: `tam-pane` wlroots backend adapter (`src/backend/`) behind `TAM_PANE_BACKEND=tam` with unit tests | Done (2026-12-07) |
| **0.5.3** | K4: Hardware acceptance on bosgame (K0 CRTC-rotation, VT switches, night light, DPMS, hotplug, S3); `tam` default DRM backend | Done (2026-12-07) |
| **0.5.4** | K5: Retire wlroots DRM path (`TAM_PANE_BACKEND=wlroots` and `WLR_BACKENDS=drm` rejected); DRM sessions unconditionally use `tam` KMS | Done (2026-12-07) |

### Phase PH07: Own the stack (0.6.x–0.8.x) — [P06-own-the-stack.md](plans/P06-own-the-stack.md)

| Version | Milestone | Status |
| --- | --- | --- |
| **0.6.0** | Direct `libinput` backend adapter (`src/backend/input_*.c`) behind `TAM_PANE_INPUT=wlr\|tam` (default `wlr`), `tp_input_ops` seam, and `test_input_backend` | Done (2026-12-07) |
| **0.6.1** | Hardware acceptance of `TAM_PANE_INPUT=tam` on bosgame (typing, modifiers, chords, mouse/wheel, VT switch; hotplug skipped) and default flip to `tam` | Done (2026-12-07) |
| **0.6.2** | Retire `wlr_libinput_backend_create`, remove `<wlr/backend/libinput.h>`, and assert zero `wlr_libinput_*` symbols (`nm -u`) | Done (2026-12-07) |
| **0.6.3** | `libtam-keymap.a` compiled keymaps, modifier state machine, and `XKB_V1` text export; pure modules decoupled from `xkbcommon` (zero `xkb_keysym_*` symbols); `TAM_PANE_KEYMAP=xkb\|tam` (default `xkb`) + `test_keymap_bridge` | Done (2026-12-07) |
| **0.6.4** | Hardware acceptance of `TAM_PANE_KEYMAP=tam` on `bosgame` and default flip to `tam` | Done (2026-12-07) |
| **0.6.5** | Retire `xkb_keymap_new_from_names` runtime rule parsing, reject `TAM_PANE_KEYMAP=xkb`, and assert zero `xkb_keysym_*`/`xkb_state_*`/`xkb_keymap_new_from_names` symbols (`nm -u`) | Done (2026-12-07) |
| **0.7.0** | Experimental libc-only `libtam-session.a` (direct logind D-Bus v1 wire client + `SCM_RIGHTS` + GPU discovery) and `tp_session` adapter behind `TAM_PANE_SESSION=wlr\|tam` (default `wlr`), with ASan/UBSan `test_session` and `test_session_adapter` | Done (2026-12-07) |
| **0.7.1** | Hardware acceptance of `TAM_PANE_SESSION=tam` on `bosgame` (boot `d881cd60`, `seat0` VT 1, 3 displays, input, VT switch) and default flip to `tam` | Done (2026-12-07) |
| **0.7.2** | Retire `wlr_session`, remove `<wlr/backend/session.h>`, reject `TAM_PANE_SESSION=wlr`, and assert zero `wlr_session_*` device-session symbols (`nm -u`) | Done (2026-12-07) |
| **0.7.3** | Direct Mesa `libgbm` DMABUF allocator (`src/backend/gbm_allocator.c`) behind `TAM_PANE_ALLOCATOR=wlr\|tam` (default `wlr`), `tp_gbm_ops` seam, `test_gbm_allocator`, and `TAM_PANE_ALLOCATOR=tam` GLES2 visuals verification | Done (2026-12-07) |
| **0.7.4** | Hardware acceptance of `TAM_PANE_ALLOCATOR=tam` on `bosgame` (boot `d881cd60`, `allocator: tam gbm (scanout+rendering, backend fd)`, 3 displays, visuals, VT switch) and default flip to `tam` | Done (2026-12-07) |
| **0.7.5** | Retire `TAM_PANE_ALLOCATOR=wlr` on DMABUF/DRM sessions (rejected in env validation + `smoke-headless.sh` check #10; `wlr_allocator_autocreate` kept only for non-DMABUF pixman headless tests) | Done (2026-12-07) |
| **0.7.6** | Explicit direct Mesa GLES2 renderer selection (`src/backend/gles2_renderer.c`) behind `TAM_PANE_RENDERER=wlr\|tam` (default `wlr`) with `test_egl_renderer` | Done (2026-12-08) |
| **0.7.7** | Hardware acceptance of `TAM_PANE_RENDERER=tam` on `bosgame` and default flip to `tam` | Done (2026-12-08) |
| **0.7.8** | Retire `TAM_PANE_RENDERER=wlr` on DRM sessions (explicit GLES2 selection unconditional; `wlr_renderer_autocreate` kept only for non-DRM headless/nested tests) | Done (2026-12-08) |
| **0.7.9** | Experimental own Xcursor theme loader (`src/backend/xcursor.c`) behind `TAM_PANE_XCURSOR=wlr\|tam` (default `wlr`), with `test_xcursor` and `smoke-headless.sh` check #12 | Done (2026-12-08) |
| **0.7.10** | CPU mapping (`begin/end_data_ptr_access` via `gbm_bo_map`) on GBM buffers so the cursor upload works on DRM; `test_gbm_allocator` 80 -> 96 checks | Done (2026-12-08) |
| **0.7.11** | Hardware acceptance of `TAM_PANE_XCURSOR=tam` on `bosgame` (loaded `default` 24x24, startup 594.2ms, typing/bindings/mouse/VT confirmed) and default flip to `tam` | Done (2026-12-08) |
| **0.7.12** | Retire `wlr_xcursor_manager` (rejected in env validation + `smoke-headless.sh` check #12; `server.cursor_mgr` field removed; zero `wlr_xcursor_*` symbols enforced) | Done (2026-12-08) |
| **0.7.13** | Per-output cursor scale for the own Xcursor loader (sized for the maximum enabled-output scale, logical hotspot, reload on output add/remove/scale change; `test_xcursor` 65 -> 88 checks) | Done (2026-12-08) |
| **libtam 0.27.0** | Experimental libc-only `libtam-wire.a` core in `libtam` (Wayland socket, framing, client/server object maps, signature-validated demarshal, `SCM_RIGHTS` fds, real libwayland 1.26 interop tests); no `tam-pane` code change | Done (2026-12-08) |
| **libtam 0.28.0** | XML protocol scanner in `libtam` generating checked-in `tam_wire_interface` stubs from `wayland.xml` (23 core interfaces); no `tam-pane` code change | Done (2026-12-08) |
| **0.7.16** | Experimental own pointer cursor (`src/backend/cursor.c`) behind `TAM_PANE_CURSOR=wlr\|tam` (default `wlr`) with `test_cursor` and `smoke-headless.sh` check #13 | Done (2026-12-08) |
| **0.7.17** | Hardware acceptance of `TAM_PANE_CURSOR=tam` on `bosgame` (`cursor: tam`, startup 607.8ms) and default flip to `tam` | Done (2026-12-08) |
| **0.7.18** | Retire `wlr_cursor` (rejected in env validation + `smoke-headless.sh` check #13; zero `wlr_cursor_*` symbols excluding `wlr_cursor_shape_*`) | Done (2026-12-08) |
| **0.7.19** | Experimental scene present (`src/backend/scene*.c`) behind `TAM_PANE_SCENE=wlr\|tam` (default `wlr`) with damage ring, growable render list, and `test_scene_*` | Done (2026-12-08) |
| **0.7.20** | Hardware acceptance of `TAM_PANE_SCENE=tam` on `bosgame` (`scene: tam`, startup 621.6ms) and default flip to `tam` | Done (2026-12-08) |
| **0.7.21** | B18: paint scene list forward so overlay dock applets are not covered | Done (2026-12-08) |
| **0.7.22** | Scene fallbacks: night-light output-state gamma, freeze snapshot helper, non-normal transform math on `tam` present path | Done (2026-12-08) |
| **0.7.23** | Retire plain `wlr_scene_output_commit` / `TAM_PANE_SCENE=wlr` (rejected in env validation + `smoke-headless.sh` check #14; zero `wlr_scene_output_commit` / `wlr_scene_output_build_state`) | Done (2026-12-08) |
| **0.7.24** | Experimental own headless test backend (`src/backend/headless.c`) behind `TAM_PANE_HEADLESS=wlr\|tam` (default `wlr`) with `test_headless_backend` and `smoke-headless.sh` check #15 | Done (2026-12-08) |
| **0.7.25** | Default flip of `TAM_PANE_HEADLESS` to `tam` after automated headless-suite acceptance (`smoke-headless.sh` check #15 unset env); `TAM_PANE_HEADLESS=wlr` stays accepted until retirement | Done (2026-12-08) |
| **0.7.26** | Retire `TAM_PANE_HEADLESS=wlr` (rejected in env validation + `smoke-headless.sh` check #15; zero `wlr_headless_*` symbols) | Done (2026-12-08) |
| **0.7.27** | Experimental own nested Wayland test backend (`src/backend/nested.c`) behind `TAM_PANE_NESTED=wlr\|tam` (default `wlr`); nested pointer suite under `TAM_PANE_NESTED=tam` at 1.0 and 1.25; `smoke-headless.sh` check #16 | Done (2026-12-08) |
| **0.7.28** | Default flip of `TAM_PANE_NESTED` to `tam` after automated nested-suite acceptance (`smoke-headless.sh` check #16 unset env; nested pointer suite at 1.0 and 1.25); `TAM_PANE_NESTED=wlr` stayed accepted until retirement | Done (2026-12-08) |
| **0.7.29** | Retire `TAM_PANE_NESTED=wlr` (rejected in env validation + `smoke-headless.sh` check #16; zero `wlr_wl_*` symbols) | Done (2026-12-08) |
| **0.7.30** | Scene nodes and the surface-leaf rule (`arch/scene.md`). `TAM_PANE_NODES=tam` opts in the freeze layer, the lock background, and overlay chrome. Live xdg, subsurface, and layer-surface trees stay on `wlr_scene` | Done (2026-12-08) |
| **0.7.31** | Client cutover onto the surface leaf under `TAM_PANE_NODES=tam` (live bind, hit-with-surface, dual-path xdg/layer/lock/xwayland/IM); presentation copies skipped on tam; default stays `wlr` | Done (2026-12-08) |
| **0.7.32** | Tam-node surface protocol delivery under `TAM_PANE_NODES=tam`: enter/leave, preferred scale, and frame-done for bound leaves; default stays `wlr` | Done (2026-12-08) |
| **0.7.33** | Tam-node disable and stack-reorder damage: hide/show and raise damage the old union while the chain is still enabled (Meta+digit Set Mode repaint); default stays `wlr` | Done (2026-12-08) |
| **0.7.34** | Hardware acceptance of `TAM_PANE_NODES=tam` on bosgame and default flip (unset/`""` → `tam`); `TAM_PANE_NODES=wlr` stays accepted until retirement | Done (2026-12-08) |
| **0.7.35** | Sync tam-node enter/preferred scale on enable, move, and surface bind (before first present) so Chromium does not paint small then expand | Done (2026-12-08) |
| **0.7.36** | Hide window until first size configure is acked; place before enable; hint monitor scale early — stops Chromium painting small then filling the tile | Done (2026-12-08) |
| **0.7.37** | Journal `show:` sequence (map → place/configure → ack → enable) and warn on first-paint size mismatch | Done (2026-12-08) |
| **0.7.38** | Chrome-first show: border + empty fill at tile size immediately; app content after size configure ack | Done (2026-12-08) |
| **0.7.39** | Themeable `window_fill_color` for empty chrome fill (default dark grey) | Done (2026-12-08) |
| **0.7.40** | Frame callbacks for windows whose content waits on the size ack (Chromium/Electron showed only the fill); ack accepts newer serials | Done (2026-12-08) |
| **0.7.41** | Surface-leaf presentation copies on tam nodes; desktop-selector without `TAM_PANE_NODES=wlr` | Done (2026-12-08) |
| **0.7.42** | Retire opt-in XWayland (`src/xwayland.c`, `include/tam-pane/xwayland.h`, `XWAYLAND=1` / `TP_XWAYLAND`, `xwayland_shell_v1` global, `xcb`/`xcb-icccm` Makefile option); no X11 apps needed (Fred, 2026-12-08) | Done (2026-12-08) |
| **0.7.43** | Port GLES2 visuals (`src/visuals.c`: rounded corners, borders, shadows, blur, animations) onto `tp_scene_node`; run `test_visuals_gles2` on `TAM_PANE_NODES=tam` and `wlr` | Done (2026-12-08) |
| **0.7.44** | Retire `TAM_PANE_NODES=wlr` and `wlr_scene` (`s->scene`, `s->scene_layout`, and all `wlr_scene_*` dual paths removed; zero `wlr_scene_*` symbols via `nm -u`) | Done (2026-12-08) |
| **0.7.45** | Stop per-motion Xcursor reload: live named-image short-circuit (invalidate on `wl_pointer.set_cursor`), named buffer cache, demote `tam xcursor: loaded` spam; `test_xcursor` cache coverage | Done (2026-12-09) |
| **0.7.46** | Fix software mouse cursor damage/frame scheduling (`output->events.damage`/`needs_frame`/`commit` in `scene.c`), stop per-motion `wlr_output_cursor_set_buffer` texture thrash and hotspot double-scaling in `cursor.c`, fix `0.7.45` reload/GPU-reset cache bugs, codebase review bugfixes (B20–B24), and maintainability refactors | Done (2026-12-09) |
| **0.7.47** | Review R3 (`reviews/R3-code-review-0.7.46.md`): fix B25–B36 (udev-monitor input hotplug, ghost device after VT switch, damage ring and GPU reset, client cursor frame callbacks, layer submenus, disabled-monitor layers and power, scroll value120, seatless activation, IPC argument and reply limits, window-capture global); damage only the client's surface damage on commit, cache KMS framebuffers per buffer and commit each flip once, skip unchanged setters, O(n) surface membership with no per-frame allocation; named test groups and `SANITIZE=1` | Done (2026-12-09) |
| **0.7.48** | Own output layout (`src/backend/output_layout.c`: geometry, auto-placement, closest-point, box intersection, change events) with unit tests; own `zxdg_output_manager_v1` (`src/xdg_output.c`) on the tp layout; retire `wlr_output_layout_*` (`nm -u`) | Done (2026-12-09) |
| **0.7.49** | Own per-output cursor compositing (`src/backend/cursor.c` + `src/backend/scene.c`: per-output image, scaled position, hotspot, visibility; whole-box damage on move/image change; paint topmost via `tp_cursor_add_to_render_pass`, also on the `visuals.c` pass); retire `wlr_output_cursor_*` (`nm -u`) | Done (2026-12-09) |
| **0.7.50** | Replace remaining `wlr_damage_ring`, `wlr_box_*`, `wlr_fbox_transform`, and `wlr_output_transform_*` with `tam-pane` geometry/damage helpers (`nm -u` zero checks) | Done (2026-12-09) |
| **0.7.51** | Experimental direct Mesa EGL/GLES2 renderer (`src/backend/egl_renderer.c` behind `wlr_renderer_impl`/`wlr_texture_impl` transition shim: DMABUF + SHM texture import, FBO, quad/rect/readback) + software SHM renderer/allocator for headless & nested, behind `TAM_PANE_RENDERER=tam\|tam-egl` (opt-in; `wlr` stays retired) | Landed on `dev` (2026-12-09; awaiting Fred trial) |
| **0.7.52** | Hardware acceptance of direct Mesa EGL/GLES2 renderer on `bosgame` (visuals, blur, shadows, night-light gamma, capture/readback, GPU-reset recovery) and default flip | Done (2026-12-09; boot `d881cd60`, session 08:08:55 EST, candidate SHA-256 `ccf6eee3…10678`: `renderer: tam egl (direct Mesa EGL/GLES2)`, AMD Renoir, startup `total=596.1ms`; Fred confirmed live pass, journal has zero ERROR lines; wlroots-audit fixes B37–B40) |
| **0.7.53** | VT switch-back resume delay fix (B42): deferred KMS resume retries on a 100 ms timer until DRM master is held, instead of waiting for a coincidental commit/idle trigger | Done (2026-12-09) |
| **0.7.54** | Retire `wlr_gles2_renderer`, `wlr_egl`, `wlr_renderer_autocreate`, `wlr_allocator_autocreate`, `wlr_swapchain`, and `wlr_color_transform` (`nm -u` zero checks): unconditional direct EGL renderer (`TAM_PANE_RENDERER=tam` rejected), deterministic allocator selection with own SHM allocator, embedded `tp_swapchain`, and `tp_color_transform` gamma via the KMS pending-gamma side channel | Done (2026-12-09; bosgame hardware acceptance: boot `d881cd60`, 09:43 EST, candidate `a252ac07…afa35`, startup `total=604.3ms`, Fred-confirmed live pass, journal zero ERROR lines) |
| **0.7.55** | Port nested test backend (`src/backend/nested.c`, split into `nested_wire.c`/`nested_seat.c`) from `libwayland-client` onto `libtam-wire.a` client mode (libtam 0.29.0 xdg-shell/viewporter/fractional-scale tables); unlink `libwayland-client.so.0` from `build/tam-pane` (`readelf -d` + `nm -u` gates in `test-retirement`). Host fractional-scale/viewporter negotiation internalized in the backend. Decisions in `arch/nested.md` | Done (2026-12-09) |
| **0.7.56** | Native `tp_backend` registry, `tp_output` mode snapshot, `tp_buffer` resolve-once view, and `tp_input_device` kind/name snapshots; retire `wlr_multi_backend` and `wlr_backend_autocreate` (`nm -u` zero checks, `test-retirement` + smoke #18); grouped commit without malloc/qsort. Decisions in `arch/backend.md` | Done (2026-12-09; hardware-accepted on `bosgame` with `0.7.59`) |
| **0.7.57** | Review R4 (`reviews/R4-code-review-0.7.56.md`): child-destroy listener in `tp_backend_registry`, nested roundtrip/dispatch/protocol/deferred-ring fixes, EGL SHM texture leak & display-reference/context fixes, multi-monitor damage clipping, cursor mixed-DPI/seam/warp/detach fixes, `xdg_output`/`output_layout`/`swapchain`/`color_transform`/`geom` fixes, and atomic-only KMS 2008–2018 hardware guards (`ADDFB2_MODIFIERS`, `GETPLANE` formats, `ARGB→XRGB`, `gamma_size`, `EBUSY` resume retry) | Done (2026-12-09; hardware-accepted on `bosgame` with `0.7.59`) |
| **0.7.58** | Scene lazy front-to-back opaque occlusion culling, `BLEND_MODE_NONE` elision, per-node cached textures, single-pixel rect fast path, damage-ring 20-rect coalescing, and direct EGL/GLES2 GL state cache, static unit-quad VBO, and single-call SHM readback (`GL_NV_pack_subimage`) | Done (2026-12-09; hardware-accepted on `bosgame` with `0.7.59`) |
| **0.7.59** | Zero-allocation KMS pageflip (`libtam-kms.a` O(N) stack grouping + scratch request), atomic hardware cursor planes, fullscreen direct scanout with negative FB poison cache, and backend RAM/CPU trims | Done (2026-12-09; bosgame hardware acceptance: boot `d881cd60`, session `11:28:56`–`11:30:18` EST, candidate SHA-256 `8c6b2854…77a2c`, `total=606.2ms`, all 3 displays `HDMI-A-1`/`DP-1`/`DP-2`, `tam-last` + `chromium`, VT switch restored in 91 ms, Fred-confirmed live pass, journal zero ERROR lines) |
| **0.8.1** | Extension protocol XML inventory, checked-in `tam_wire_interface` tables, and `make check-protocols` drift and wire-parity checks. Decisions in [arch/protocols.md](arch/protocols.md). | Done on `dev` |
| **0.8.2** | Native Wayland server core (`src/wire/{display,registry,security}.c`) on `libtam-wire.a` + `tam_loop`: `wl_display`, `wl_registry`, `wl_callback`, `wl_fixes`, `wp_security_context_manager_v1`, global filter + UID/role grants, with `libwayland-client` interop tests. Decisions in [arch/wire-server.md](arch/wire-server.md). | Done on `dev` |
| **0.8.3** | Core buffer & surface protocols on `libtam-wire.a`: `wl_compositor`, `wl_surface`, `wl_region`, `wl_subcompositor`, `wl_subsurface`, `wl_shm`, `wl_shm_pool`, `wl_buffer`, `zwp_linux_dmabuf_v1`, `wp_viewporter`, `wp_fractional_scale_manager_v1`, `wp_presentation` (drops legacy `wl_drm`; omits `wp_linux_drm_syncobj_manager_v1` unless a real client requires explicit sync). Decisions in [arch/wire-surfaces.md](arch/wire-surfaces.md). | Done on `dev` |
| **0.8.4** | Core output & seat protocols on `libtam-wire.a`: `wl_output`, `zxdg_output_manager_v1`, `wl_seat`, `wl_keyboard` (emitting `libtam-keymap.a` `XKB_V1` memfd directly), `wl_pointer`, `wp_cursor_shape_manager_v1` in the private-socket native server. Decisions in [arch/wire-output-seat.md](arch/wire-output-seat.md). | Done on `dev` |
| **0.8.5** | Window shell protocols on `libtam-wire.a`: `xdg_wm_base` (`xdg_surface`, `xdg_toplevel`, `xdg_popup`, `xdg_positioner`), `zxdg_decoration_manager_v1`, `xdg_activation_v1`. Decisions in [arch/wire-window-shell.md](arch/wire-window-shell.md). | Done on `dev` |
| **0.8.6** | Layer-shell protocol on `libtam-wire.a`: `zwlr_layer_shell_v1` (`zwlr_layer_surface_v1`, exclusive zones, keyboard interactivity, overlay focus gating, layer popups). Decisions in [arch/wire-layer-shell.md](arch/wire-layer-shell.md). | Done on `dev` |
| **0.8.7** | Clipboard & drag-and-drop protocols on `libtam-wire.a`: `wl_data_device_manager`, `zwp_primary_selection_device_manager_v1`, `zwlr_data_control_manager_v1`, `ext_data_control_manager_v1`. Decisions in [arch/wire-data-device.md](arch/wire-data-device.md). | Done on `dev` |
| **0.8.8** | Desktop shell & bar protocols on `libtam-wire.a`: `zwlr_foreign_toplevel_manager_v1`, `ext_foreign_toplevel_list_v1`, `ext_workspace_manager_v1` (drives `tam-dock`). Decisions in [arch/wire-desktop-shell.md](arch/wire-desktop-shell.md). | Done on `dev` |
| **0.8.9** | Lock, idle, and shortcut-inhibition protocols on `libtam-wire.a`: `ext_session_lock_manager_v1`, `ext_idle_notifier_v1`, `zwp_idle_inhibit_manager_v1`, `zwp_keyboard_shortcuts_inhibit_manager_v1` (drives `tam-hide`). Decisions in [arch/wire-lock-idle.md](arch/wire-lock-idle.md). | Done on `dev` |
| **0.8.10** | Output management, power, and gamma protocols on `libtam-wire.a`: `zwlr_output_manager_v1`, `zwlr_output_power_manager_v1`, `zwlr_gamma_control_manager_v1`. Port `tam-pane-output` to libtam-wire. Decisions in [arch/wire-output-control.md](arch/wire-output-control.md). | Done on `dev` |
| **0.8.11** | Screen capture protocols on `libtam-wire.a`: `zwlr_screencopy_manager_v1`, `ext_image_copy_capture_manager_v1`, `ext_output_image_capture_source_manager_v1`, `ext_foreign_toplevel_image_capture_source_manager_v1` (drives `tam-shot` & capture portal). SHM and DMA-BUF targets. [Design](arch/wire-capture.md). | Done in Develop |
| **0.8.12** | Text-input and input-method protocols on `libtam-wire.a`: `zwp_text_input_manager_v3`, `zwp_input_method_manager_v2` (input popups + keyboard grab). [Design](arch/wire-ime.md). | Done in Develop |
| **0.8.13** | Native region algebra for surface state, damage, occlusion, and clipping. Pixman remains at the wlroots ABI boundary. [Design](arch/region.md). | Done in Develop |

#### Native compositor cutover

Earlier design notes use `0.8.14` for the whole cutover. The table below
gives the current schedule. The first hardware trial on `0.8.24`
found input and redraw regressions. The fixes are in `0.8.25`;
the 0.8.25 trial found a dock crash, a Go menu fault and a missed
VT-switch pause, fixed in `0.8.26`. Full hardware acceptance is scheduled for `0.8.27`.

Keep the existing public socket through `0.8.22` and verify the native
integrations on a private connection. At `0.8.23` and `0.8.24`, compare
frame completion, median and p95 frame times, and compositor CPU against
`0.8.13` for both the SHM and synchronized-subsurface workloads in the
[headless presentation comparison](perf/PR16-backend-dispatch.md).

| Version | Milestone | Status |
| --- | --- | --- |
| **0.8.14** | Move compositor and backend dispatch to `tam_loop`. Apply native SHM and DMA-BUF attachments to scene leaves, with buffer lifetime and EGL readback coverage. [Design](arch/native-cutover.md). | Done (2026-12-11) [Fred’s acceptance](work/W147-0.8.14-acceptance) |
| **0.8.15** | Connect native XDG windows, layer surfaces, and popups to the scene. Apply subsurface transactions in stacking order and verify map, unmap, and teardown. [Design](arch/native-cutover.md#native-role-placement). | Done in Develop (2026-12-11), automated checks passed |
| **0.8.16** | Connect native outputs and seat to the compositor. Verify output membership, preferred scale, keyboard and pointer focus, cursor updates, and keymap delivery. [Design](arch/native-cutover.md#native-outputs-and-seat). | Done in Develop (2026-12-11) |
| **0.8.17** | Route completed backend frames to native presentation feedback and session-lock tokens. Connect idle notification, idle inhibition, and shortcut inhibition. [Design](arch/native-cutover.md#native-presentation-lock-and-idle). | Done in Develop (2026-12-11) |
| **0.8.18** | Connect native clipboard, primary selection, data control, and drag-and-drop to the live seat. | Done in Develop (2026-12-11) |
| **0.8.19** | Connect native foreign-toplevel and workspace protocols to compositor state. Verify `tam-dock` updates and actions. | Done in Develop (2026-12-11) |
| **0.8.20** | Connect native output management, power, and gamma to backend state. Verify `tam-pane-output`, DPMS, and night light. | Done in Develop (2026-12-11) |
| **0.8.21** | Connect native output and window capture to the renderer. Verify SHM and DMA-BUF targets. | Done in Develop (2026-12-11) |
| **0.8.22** | Connect native text input and input methods, including popups and keyboard grabs. [Design](arch/native-cutover.md#native-text-input-and-input-methods). | Done in Develop (2026-12-11) |
| **0.8.23** | Switch `WAYLAND_DISPLAY` to the native server. Preserve global filtering and role grants. Gate the switch on headless parity with `0.8.13`. | Done in Develop (2026-12-11). [Measurements](perf/PR18-milestone-0.8.23.md) |
| **0.8.24** | Remove the legacy event-loop watch, remaining wlroots ABI adapters, Pixman boundary, and XKB bridge. Check production symbols and repeat headless parity. | Done in Develop (2026-12-11). [Measurements](perf/PR20-native-adapters.md). Type-level output/buffer/seat/renderer shells remain until 0.8.29 unlink. |
| **0.8.25** | Fix dock popup grabs, input focus, and native frame callbacks found in the 0.8.24 trial. | Done in Develop. [B43–B46](bugs/README-bugs) |
| **0.8.26** | Fix the dock crash on a popup reposition before map, the false desktop clicks that close the Go menu, and the stranded logind pause that kept tam-pane drawing after a VT switch, found in the 0.8.25 trial. | Done in Develop. [B47–B49](bugs/README-bugs) |
| **0.8.27** | Hardware acceptance of the native cutover (full daily-driver proof: 3 displays, `tam-dock`, `tam-last`, `tam-hide`, `tam-keys`, `tam-shot`/portal capture, Chromium/Electron, GTK/Qt, night light, VT switch, S3 suspend/resume, clipboard, chords, visuals) | In Develop (2026-12-12). [Live checks on the same compositor code](work/W161-0.8.27-hardware-acceptance). |
| **0.8.28** | Build the production binaries without `wayland-scanner` and drop direct ELF dependencies on `xkbcommon` and `pixman-1`. Keep the fixture and reference-client checks. | Done in Develop (2026-12-12). [Production link split](work/W162-production-link-split). |
| **0.8.29** | Replace the remaining wlroots output, buffer, seat, and renderer objects. Remove the remaining production build dependencies on `wlroots-0.20`, `wayland-server`, `xkbcommon`, and `pixman-1`. Enforce `readelf -d build/tam-pane` `NEEDED` == `{libc, libm, libEGL, libGLESv2, libgbm, libinput}`. Complete hardware acceptance, retire `wlroots0.20` from Tamlinux Northern Torch, and close P6. | Done in Develop (2026-12-12) except hardware acceptance: production links exactly the six libraries ([PR21](perf/PR21-native-compositor.md), [R5](reviews/R5-compositor-ownership-0.8.29.md), [W163](work/W163-native-compositor)). Fred accepted `0.8.30`, which carries this compositor, on hardware on 2026-12-14 ([W164](work/W164-0.8.30-hardware-acceptance)); P6 is closed. Removing `wlroots0.20` from other hosts is a separate approved step. |
| **0.8.30** | Fix Cursor and other Electron windows opening empty on 0.8.29: deferred first-show content got no frame callbacks in the native production build. Add a production-binary headless check for frame-paced clients. | Done in Develop (2026-12-12). [B50](bugs/B50-electron-blank-on-native-frame-gap.md) |

Follow-up · [speed slice](plans/P06-own-the-stack.md#speed-slice)

| Version | Milestone | Status |
| --- | --- | --- |
| **0.8.53** | Keep presentation feedback without full-window repainting. [W185](work/W185-presentation-repaint) | Done in Develop |
| **0.8.54** | Draw in ordinary memory when there is no usable graphics card. [W186](work/W186-draw-in-ordinary-memory) | Done in Develop |
| **0.8.55** | Run the same macro by held, built and menu chord (KB03). [W187](work/W187-one-macro-three-routes) | Done in Develop |
| **0.8.56** | Update part of a window at any scale (SP06) | Planned |

### Phase PH09: Keyboard actions (0.8.48–0.9.x) — [P09-composer.md](plans/P09-composer.md)

Say "Do the next work slice for tam-pane" to continue.

| Version | Milestone | Status |
| --- | --- | --- |
| **0.8.55** | Run the same macro by held, built and menu chord (KB03) | Done in Develop |
| **0.9.0** | Insert text into the focused editor (KB04). [W188](work/W188-insert-text) | Done in Develop |
| **0.9.1** | Load action files and run by ID (KB09). [W189](work/W189-load-action-files) | Done in Develop |
| **0.9.4** | Mirror Mode shows one arrangement on every display (B58). [W192](work/W192-one-mirror-arrangement) | Done in Develop; Fred has not tried it |
| **0.9.15** | The Makefile describes programs and tests once, and edits build faster. [W201](work/W201-describe-tests-once) | Done in Develop |
| **0.9.16** | The dock's weather test expects an applet of `tam-lets`. [W202](work/W202-weather-applet-test) | Done in Develop |
| **0.9.21** | The dock's clock input test uses the calendar applet. [W206](work/W206-calendar-applet-test) | Done in Develop |
| **0.9.31** | A launch notice needs no reply; the region picker proof. [W214](work/W214-launch-notices) | Done in Develop |
| **0.9.30** | The frame of a program that is starting, its message and its times. [W213](work/W213-launch-frames) | Done in Develop; Fred has not tried it |
| **0.9.22** | Input test for the Monitors applet. [W207](work/W207-monitor-applet-test) | Done in Develop |
| **0.9.20** | A tam-pane in a window gets Meta keys and Meta+drag. [W205](work/W205-nested-takes-meta) | Done in Develop; Fred has not tried it |
| **0.9.19** | The dock's Agents input test uses the applet. [W204](work/W204-agents-applet-test) | Done in Develop |
| **0.9.18** | `make SANITIZE=1 test` passes with the leak checker on. [W203](work/W203-close-egl-display) | Done in Develop |
| **0.9.17** | The EGL display closes after its last renderer (B62). [W203](work/W203-close-egl-display) | Done in Develop |
| **0.9.10** | The tides test also locks the screen with the panel open. [W196](work/W196-close-panels-like-popups) | Done in Develop |
| **0.9.13** | A dragged window lands where the indicator shows it (B61). [W199](work/W199-drop-where-shown) | Done in Develop; Fred has not tried it |
| **0.9.11** | The composer stays open when the mouse moves (B59), PrtSc photographs it, and its text uses a real font (B60). [W197](work/W197-composer-stays-open) | Done in Develop; Fred has not tried it |
| **0.9.9** | The input test checks the panel of an applet as it checks the dock's popups (tides). [W196](work/W196-close-panels-like-popups) | Done in Develop |
| **0.9.8** | A press outside an applet's panel only closes it, as with a popup. [W196](work/W196-close-panels-like-popups) | Done in Develop; Fred has not tried it |
| **0.9.7** | A panel keeps the keyboard it took, for the dock's applets. [W195](work/W195-panels-keep-the-keyboard) | Done in Develop; Fred has not tried it |
| **0.9.6** | Meta+left drag moves the dock between the top and bottom edges. [W194](work/W194-drag-the-dock) | Done in Develop; Fred has not tried it |
| **0.9.5** | Meta+number selects a tag and focuses its display in Set Mode. [W193](work/W193-set-tags) | Done in Develop |
| **0.9.3** | The idle clock is a build value; headless tests ask the dock and compositor for their state | Done (2026-12-25) |
| **0.9.2** | Show and run sequences in the composer (KB13). [W190](work/W190-composer-sequences) | Done in Develop |

## How a milestone is done

A milestone is done when its acceptance checks in the phase plan pass and
Fred has tried the build. The native cutover has a full physical
acceptance milestone at `0.8.27`. The earlier Develop milestones record
their own verification. When a milestone lands, bump `VERSION` and update its
status in the phase plan and this roadmap in the same change.
