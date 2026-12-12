# B48: Clicks in the Go menu close it

- **Status:** Fix available
- **Severity:** high
- **Affected versions:** 0.8.25 observed, native public socket since 0.8.23
- **Fixed in:** 0.8.26
- **Reported:** 2026-12-11, by Fred Horch

## What happens

Left-clicking empty desktop opens the dock's Go menu. Clicking System
in it should open a submenu with Logout. The whole menu closes instead.

## What should happen

Clicks inside a dock menu or on the bar reach the dock only. Only a
click on empty desktop space (or a background-layer surface such as a
wallpaper) is a desktop click.

## Steps to reproduce

Subscribe to `desktop.click`, map a layer surface above the background
layer, and left-click on it. 0.8.25 emits `desktop.click`.

## Cause

`emit_desktop_click` decided "desktop" from the legacy `tp_client_at`
lookup. That lookup returns a `wlr_surface`, which native wire clients
never have, so under the native public socket every left click that
missed a window counted as a desktop click: the bar, dock panels,
notifications and the Go menu's own overlay. tam-twig subscribes to
`desktop.click` (`src/menu-control.c`) and closes any open menu on it,
so the click on System closed the Go menu.

## Fix and verification

`tp_native_desktop_at` hit-tests the native scene. A press is a desktop
click only when no native surface above the background layer is under
the cursor and no popup grab will take the press. Legacy behaviour also
excluded presses during a seat grab.

The native public input test loads a `desktop.click` hook, clicks a
TOP-layer panel (no event) and empty space on a second output (one
event). The first check fails on 0.8.25 and passes on 0.8.26. Physical
verification is pending.
