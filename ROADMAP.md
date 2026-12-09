# tam-pane roadmap

`tam-pane` is Tamlinux's tiling Wayland compositor with Lua configuration,
written in C17 on top of `libtam`.

- **Current version:** `0.7.41` (branch `dev`)
- **Progress:** 5 of 8 phases done (P1–P3, P5, P8 done; P4 hardware Test pending)
- **Versioning:** Semantic versioning; during 0.x, minor marks a phase and
  patch marks milestones or fixes within it.

## Phase summary

| Phase | Versions | Goal | Plan | Status |
| --- | --- | --- | --- | --- |
| **P1** | 0.0.x | Foundation: headless/nested compositor, tags, dwindle tiling, layer-shell, multi-monitor | [P1-foundation.md](plans/P1-foundation.md) | Done |
| **P2** | 0.1.x | Embedded Lua 5.5 config, bindings, hooks, window rules, live reload, and R1 hardening | [P2-lua.md](plans/P2-lua.md) | Done (2026-11-22) |
| **P3** | 0.2.x | Daily-driver parity: shell/capture/text protocols, IPC, layouts, chords, monitor/input polish | [P3-daily-parity.md](plans/P3-daily-parity.md) | Done (2026-11-26) |
| **P4** | 0.3.x | Dogfood in Tamlinux 0.7 with Quickshell, `fred.*` plugins, and headless desktop tests | [P4-dogfood-tamlinux-0.7.md](plans/P4-dogfood-tamlinux-0.7.md) | In progress |
| **P5** | 0.4.x | Own GLES visuals on Mesa: borders, rounded corners, shadows, blur, animations | [P5-visuals.md](plans/P5-visuals.md) | Done (2026-11-28) |
| **P6** | 0.6.x–0.8.x | Own the stack: replace xkbcommon, libwayland-server, and wlroots via `libtam` + Mesa + direct `libinput` | [P6-own-the-stack.md](plans/P6-own-the-stack.md) | In progress (`0.7.41`, surface-leaf presentation copies; B19 first-paint flash open; `TAM_PANE_NODES` default `tam`; nested `wlr` retired in `0.7.29`; `libtam-wire.a` + XML scanner in `libtam 0.28.0`) |
| **P7** | 1.0.0 | Retire Hyprland; `tam-pane` becomes Tamlinux's sole compositor (only on Fred's word) | [P7-retire-hyprland.md](plans/P7-retire-hyprland.md) | Planned |
| **P8** | 0.5.x | Own the KMS output backend through wlroots' backend interface; permanently fixes B14 | [P8-kms-backend.md](plans/P8-kms-backend.md) | Done (2026-12-07; `0.5.4`) |

## Decided

Fred decided these on 2026-11-17:

- `tam-pane` is developed while the workstation runs Tamlinux 0.6.x on
  Hyprland.
- Dogfooding starts with Tamlinux 0.7.x, using `tam-pane` 0.3.x.
- This replaces the earlier plan to move Tamlinux 0.7 to Sway.
- Removing dependencies (Phase P6) continues while `tam-pane` is in daily
  use.

## Phases and milestones

### Phase P1: Foundation (0.0.x) — [P1-foundation.md](plans/P1-foundation.md)

| Version | Milestone | Status |
| --- | --- | --- |
| **0.0.1** | Plain Make build, headless backend, client mapping, tag and dwindle unit tests | Done |
| **0.0.2** | First nested run under Hyprland: focus, keyboard, pointer, compiled-in Meta bindings | Done |
| **0.0.3** | Interactive tags: view, toggle, move window to tag, previous view | Done |
| **0.0.4** | Dynamic dwindle tiling, keyboard/mouse resize, floating windows, fullscreen | Done |
| **0.0.5** | `layer-shell` and multiple monitors (Quickshell bar and cross-monitor moves) | Done |

### Phase P2: Lua and R1 hardening (0.1.x) — [P2-lua.md](plans/P2-lua.md)

| Version | Milestone | Status |
| --- | --- | --- |
| **0.1.0** | In-tree Lua 5.5, `~/.config/tam-pane/init.lua` settings, instruction budget guard | Done |
| **0.1.1** | Key bindings and dispatchers from Lua (compiled-in table removed) | Done |
| **0.1.2** | Event hooks: window open/close/focus, tag change, monitor add/remove | Done |
| **0.1.3** | Window rules matching app id and title for tags, floating, size, and monitor | Done |
| **0.1.4** | Live config reload with error reporting and last-good config preservation | Done |
| **0.1.5–0.1.19** | Review R1 hardening (`reviews/R1-code-review-0.1.4.md`): B1–B9 fixes, privileged-protocol filter, explicit focused window | Done (2026-11-22) |

### Phase P3: Daily-driver parity (0.2.x) — [P3-daily-parity.md](plans/P3-daily-parity.md)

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

### Phase P4: Dogfood in Tamlinux 0.7 (0.3.x) — [P4-dogfood-tamlinux-0.7.md](plans/P4-dogfood-tamlinux-0.7.md)

| Version | Milestone | Status |
| --- | --- | --- |
| **0.3.0** | P4 dogfood baseline & R1-17 hardening (keyboard grouping, full Lua pattern validation, UTF-8 truncation, async nested scale, NULL checks); packaged with login session entry and Hyprland fallback in Tamlinux 0.7 | Done (2026-11-27) |
| **0.3.1** | Quickshell and `fred.*` plugins operate through `tam-pane` IPC; headless desktop tests switch from Sway (wired in Tamlinux 0.7.x; hardware Test pending) | In progress |
| **0.3.x** | Fixes from daily use, recorded in `bugs/` | Planned |

### Phase P5: Visuals (0.4.x) — [P5-visuals.md](plans/P5-visuals.md)

| Version | Milestone | Status |
| --- | --- | --- |
| **0.4.0** | Own Mesa GLES2 visuals module (`src/visuals.c`): rounded corners, rounded borders, and analytical SDF drop shadows (plain scene path when off, zero idle frames; scene-rect borders already landed in `0.2.11`/`0.2.17`) | Done (2026-11-27) |
| **0.4.1** | Keep release-bound shortcut keys out of client input (B11) | Fix available |
| **0.4.2** | Confirm or cancel one-hand chords with the opening key | Fix available |
| **0.4.3** | Dual-Kawase blur behind transparent windows and panels, with `wlr_damage_ring` damage tracking | Done (2026-11-27) |
| **0.4.4** | Animations for open, close, move, and tag change, driven by the frame clock and off by default on battery | Done (2026-11-28) |
| **0.4.5** | Release a Meta-dragged tiled window over another tiled window to split that window's tile (W52) | Done (2026-11-28; Fred accepted live) |
| **0.4.6** | Dogfood follow-ups from 0.7.8: shortcut inhibition for focused clients and `tp.focused_window()` for terminal-aware bindings (W53) | Landed on `dev` (2026-11-28) |
| **0.4.8** | Route keyboard focus to grabbing layer popups and restore it on dismissal (W56) | On dev |
| **0.4.7** | Correct nested Wayland pointer mapping at fractional scale (W55) | On dev |
| **0.4.11** | Remove a monitor without aborting: take its scene output and layout place away before moving its windows (B12, W66) | On dev |
| **0.4.12** | Configurable native idle blanking, input wake and suspend | Implemented |

### Phase P8: Own the KMS output backend (0.5.x) — [P8-kms-backend.md](plans/P8-kms-backend.md)

| Version | Milestone | Status |
| --- | --- | --- |
| **0.5.0** | K1: `libtam-kms.a` read side, pure routing solver, and whole-device atomic request builder | Done (2026-12-07) |
| **0.5.1** | K2: `libtam-kms.a` atomic apply, blob lifetime, raw-ioctl DMABUF import, flip events, and netlink hotplug | Done (2026-12-07) |
| **0.5.2** | K3: `tam-pane` wlroots backend adapter (`src/backend/`) behind `TAM_PANE_BACKEND=tam` with unit tests | Done (2026-12-07) |
| **0.5.3** | K4: Hardware acceptance on bosgame (K0 CRTC-rotation, VT switches, night light, DPMS, hotplug, S3); `tam` default DRM backend | Done (2026-12-07) |
| **0.5.4** | K5: Retire wlroots DRM path (`TAM_PANE_BACKEND=wlroots` and `WLR_BACKENDS=drm` rejected); DRM sessions unconditionally use `tam` KMS | Done (2026-12-07) |

### Phase P6: Own the stack (0.6.x–0.8.x) — [P6-own-the-stack.md](plans/P6-own-the-stack.md)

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
| **0.7.x** | GLES2 visuals tam-path; `wlr` node retirement for `TAM_PANE_NODES`; `pixman` stays until `0.8.x` | Planned |
| **0.8.x** | Port protocols & main loop onto `libtam-wire.a`; unlink `wlroots`, `libwayland-server`, and `libxkbcommon` (goal: libc, `libtam`, Mesa, `libinput`) | Planned |

### Phase P7: Retire Hyprland (1.0.0) — [P7-retire-hyprland.md](plans/P7-retire-hyprland.md)

| Version | Milestone | Status |
| --- | --- | --- |
| **1.0.0** | `tam-pane` becomes the only Tamlinux compositor and Hyprland is removed (only on Fred's word) | Planned |

## How a milestone is done

A milestone is done when its acceptance checks in the phase plan pass and
Fred has tried the build. When a milestone lands, bump `VERSION`, update
the phase plan's status, and update this roadmap in the same change.
