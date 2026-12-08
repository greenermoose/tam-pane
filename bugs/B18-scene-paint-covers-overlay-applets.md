# B18: Tam scene present paints overlay applets under windows

- **Status:** Verified
- **Severity:** high
- **Affected versions:** 0.7.19 (opt-in `TAM_PANE_SCENE=tam`) and 0.7.20
  (default `tam`)
- **Fixed in:** 0.7.21
- **Reported:** 2026-12-08, by Fred ("Mouse over / hover is not showing
  applets from top bar."; Chromium menus also invisible until the
  same fix)
- **Found by:** Cursor, diagnosing Fred's report on bosgame after the
  0.7.20 default flip

## What happens

Hovering a top-bar dock applet does not show its panel or tooltip. The
dock still opens the layer popup (input and mapping work); the picture
is missing because lower scene layers draw over it.

## What should happen

Overlay-layer popups (dock applets, hover panels) paint above tiled
windows, bottom layers, and the wallpaper.

## Steps to reproduce

On a DRM session with `TAM_PANE_SCENE=tam` (default since 0.7.20), hover
a top-bar applet. No panel appears. Escape with `TAM_PANE_SCENE=wlr`
(or `sh scene-wlr.sh`) and the same hover works again.

## Cause

`collect_nodes` in `src/backend/scene.c` walks the scene tree bottom to
top and appends entries in wlroots rendering order. `paint_entries`
then iterated the list in reverse, so overlay nodes painted first and
windows or the background covered them. The visuals GLES path paints
forward and did not show the bug when effects were active.

## Fix and verification

Paint the collected list forward (bottom to top). Journal for the
acceptance build of 0.7.20: boot `d881cd60`, `11:05:11` EST,
`scene: tam (render list)`. Fix commit `ef8b826` (`0.7.21`).

Verified on bosgame (boot `d881cd60`, `11:15:28` EST, `tam-pane
0.7.21`, `scene: tam (render list)`, startup `total=597.8ms`): Fred
confirmed top-bar hover applets and Chromium menus both work again.
`tests/test_scene_list` keeps the bottom-to-top list contract.
