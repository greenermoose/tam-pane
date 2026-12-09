# R3: independent code review of tam-pane 0.7.46

- **Date:** 2026-12-09
- **Reviewer:** Claude Code 2.1.340, Claude Opus 5.5
- **Revision:** 94f2be7 (dev), the 0.7.46 code with R2 recorded
- **Scope:** all first-party code in `src/`, `include/` and `tests/`,
  checked against wlroots 0.20 (`~/Code/wlroots`) and libinput
  (`~/Code/libinput`) as references, building on R2. The goals were
  bugs, then speed, memory and code size against wlroots. Not
  reviewed: the vendored Lua, upstream code, or a live DRM, hotplug,
  VT-switch or GPU-reset session.

## Summary

R3 found twelve bugs that the earlier reviews and the B1-B24 records do
not cover (B25-B36), four efficiency gaps against wlroots (E1-E4) and
three refactors (R1-R3, which close or narrow R2's findings). All of
them are fixed in 0.7.47. The fixes are commits 51f0980 to 8fd9ec9 and
the commit that adds this record. `make test` passes. The unit group
is clean under ASan and UBSan, and the input group passes under them
with leak detection off.

The two bugs most likely to affect daily use: a keyboard or mouse
plugged in after start-up could stall the compositor for up to two
seconds (B25), and submenus of dock and tray menus never appeared
(B29). The largest efficiency gain: a surface commit used to rebuild
and repaint the whole window, and now repaints only the client's damage
(E1).

## Findings

### Bugs

Each bug has a full record in `bugs/`.

- **B25 Hotplug stalls the compositor (high).** tam-pane listened to
  kernel uevents, which arrive before udev has tagged the device.
  libinput's path backend then polls with `msleep` for up to 2 s
  (`path-seat.c`) on the compositor thread. Now tam-pane listens to the
  udev monitor group with credential checks and a bounded libudev
  header parser.
  **Status:** fixed in 51f0980 (0.7.47); hardware check pending.
- **B26 A ghost device stays after a VT switch (medium).**
  `libinput_resume` makes new device objects, but the tracked-path table
  kept the old ones, so a later unplug removed nothing.
  **Status:** fixed in 51f0980 (0.7.47); hardware check pending.
- **B27 The damage ring matches stale buffers, and there is no repaint
  after GPU reset (medium).** Ring slots kept raw buffer pointers, so a
  new buffer at a freed address could get partial damage.
  **Status:** fixed in 51f0980 (0.7.47).
- **B28 Client cursor surfaces get no frame callbacks or enter/leave
  (medium).**
  **Status:** fixed in df89d2a (0.7.47); hardware check pending.
- **B29 Submenus of layer popups never appear (high).** There was no
  `new_popup` listener on layer popups after the 0.7.31 cutover. Nested
  window popups were also misplaced, and first-level window popups were
  off by the border width.
  **Status:** fixed in b5cda11 (0.7.47); hardware check pending.
- **B30 Layer and lock surfaces of a disabled monitor stay visible and
  focusable (medium).**
  **Status:** fixed in b5cda11 (0.7.47).
- **B31 Power-on lights a monitor the user disabled (medium).**
  **Status:** fixed in b5cda11 (0.7.47).
- **B32 `scroll_factor` is ignored by value120 clients, and natural
  scroll leaves the direction hint unflipped (medium).**
  **Status:** fixed in b5cda11 (0.7.47); hardware check pending.
- **B33 Seatless activation tokens take focus (medium).**
  **Status:** fixed in b5cda11 (0.7.47), with a headless test.
- **B34 A too-long optional IPC argument acts on the focused window
  (medium).** This was a side effect of the B24 fix.
  **Status:** fixed in b5cda11 (0.7.47), with test_ipc cases.
- **B35 A large IPC reply disconnects the client (medium).**
  **Status:** fixed in b5cda11 (0.7.47), with test_ipc cases.
- **B36 The window-capture global is offered but does nothing (low).**
  **Status:** fixed in b5cda11 (0.7.47) by withdrawing the global until
  roadmap 0.8.10.

### Efficiency

- **E1 Every surface commit rebuilt and repainted the whole window.**
  `surface_bind_sync` freed and reallocated every buffer node and
  damaged the whole window on each commit of any surface in the tree.
  Now, when the subsurface tree's structure is unchanged, the committed
  surface's node is updated in place, and only
  `wlr_surface_get_effective_damage` is damaged, translated to layout
  coordinates (as wlroots does). Map and unmap of every surface in the
  tree are watched, so a subsurface mapped on its parent's commit is
  not missed. That gap was found by the new `test_scene_surface`, which
  drives a real client.
  **Status:** fixed in 2571fbb (0.7.47).
- **E2 Every page flip imported a new framebuffer and ran a TEST_ONLY
  commit first.** That was five ioctls per frame per output
  (PRIME_FD_TO_HANDLE, ADDFB2, GEM_CLOSE, TEST, commit) plus RMFB on
  the next flip. Framebuffers are now cached on the buffer through a
  `wlr_addon`, as wlroots' `drm_fb` does, and a flip commits once,
  since an atomic commit is all-or-nothing.
  **Status:** fixed in 3fa3970 (0.7.47).
- **E3 Unchanged setters still added damage.** Rect color and buffer
  source box now return early when nothing changed.
  **Status:** fixed in 4f94c6f (0.7.47).
- **E4 Surface membership work was O(n^2) per frame and allocated
  memory each frame.** Tracks are now found through a `wlr_addon` on
  the surface and marked with an epoch, so this work is O(n) with no
  allocation per frame.
  **Status:** fixed in 4f94c6f (0.7.47).

### Refactors

- **R1 Output membership as a list (R2 finding 1, scene part).** The
  16-slot `outs[]` array became a `wl_list`, with no cap and no snapshot
  arrays. The input (64) and cursor (32 devices, 16 outputs) tables
  stay fixed; their bounds are now documented in
  `input_internal.h` and `cursor.c`.
  **Status:** fixed in 4f94c6f (0.7.47).
- **R2 The `input_device.c` event switch looks up the slot once.** Eight
  copies of the lookup block are gone.
  **Status:** fixed in 51f0980 (0.7.47).
- **R3 Named test groups and `SANITIZE=1` (R2 finding 3).**
  `make test-unit`, `test-retirement`, `test-headless` and `test-input`
  can each run alone, and `make test` runs all four in order. The
  pointer drag outline and drop preview now share one builder.
  **Status:** fixed in 8fd9ec9 (0.7.47).

## Considered and not done

- **A shared spawn helper for the locker and capture launchers.**
  Rejected. It would pull libwayland into `spawn.c`, which tests link on
  its own, to save about ten lines.
- **The Xcursor image is sized for the largest output scale.**
  `wlr_output_cursor_set_buffer` does not scale it down, so the cursor
  is too large on lower-scale outputs, despite the comment in
  `xcursor.c`.
  **Status:** open; the per-output cursor milestone (0.7.49) owns it.
- **R2 finding 2 (split surface/output membership out of
  `scene_node.c`).** Partly addressed. E4 and R1 made the membership
  code smaller and linear. It is still in `scene_node.c`, which is now
  1,762 lines (was 1,790).

## Limits

No live DRM, hotplug, VT-switch or GPU-reset session was run. B25,
B26, B28, B29 and B32, and the idle-power effect of E1 and E2, need
Fred's checks on bosgame. The submenu path (B29) and the client cursor
path (B28) have no harness client yet and were checked by reading the
code. Runtime evidence is `make test`, plus the unit and input groups
under ASan/UBSan.
