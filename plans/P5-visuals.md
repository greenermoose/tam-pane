# P5: Visuals (0.4.x)

**Status:** done (`0.4.0`, `0.4.3`, and `0.4.4` landed on `dev`
2026-11-27–2026-11-28; `0.4.6` carries two dogfood follow-ups from
Tamlinux 0.7.8).

## Goal

The visual polish Fred expects from Hyprland and MangoWM, written in our
own small renderer module on Mesa, without scenefx.

## Versions

- **0.4.0** Rounded corners, rounded borders, and analytical SDF drop
  shadows in our own Mesa GLES2 visuals module (`src/visuals.c`,
  `src/visuals_math.c`), with plain `wlr_scene` rendering when all effects
  are off and zero frames rendered when idle. (Focused and unfocused
  scene-rectangle window borders already landed early in `0.2.11` and
  `0.2.17`.) — **Done (2026-11-27).**
- **0.4.3** Dual-Kawase blur behind transparent windows and panels, with
  `wlr_damage_ring` damage tracking so idle screens cost nothing and
  undamaged blurred surfaces skip GPU blur work (`blur_enabled`,
  `blur_radius`, `blur_passes`, `blur_panels`). — **Done (2026-11-27).**
- **0.4.4** Animations for open, close, move and tag change, driven by
  the frame clock and off by default on battery (`animations_enabled`,
  `animations_on_battery`, `animation_duration_ms`, `animation_curve`). —
  **Done (2026-11-28).**
- **0.4.6** Dogfood follow-ups already in the 0.7.8 source pin:
  `zwp_keyboard_shortcuts_inhibit_manager_v1` for clients that need their
  own shortcuts, and `tp.focused_window()` for terminal-aware copy/paste
  bindings. — **Landed on `dev` (2026-11-28).**

## Acceptance

- An idle desktop draws no frames (check the frame counter over a minute).
- Every effect can be turned off from Lua, and with all of them off, the
  render path is the plain scene path.

## Dependencies

- Uses: Mesa GLES (already present through wlroots' renderer).
- Does not add scenefx. Mango wove scenefx through 26 of its files; ours
  stays inside one module.

## Risks

- **Energy.** Blur and animations cost GPU time. They are off when idle
  and can be off for good.

## Open points

- None.
