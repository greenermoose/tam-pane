# B29: Submenus of dock and tray menus never appear

- **Status:** Fix available
- **Severity:** high
- **Affected versions:** 0.7.31–0.7.46
- **Fixed in:** 0.7.47
- **Reported:** 2026-12-09, by Claude Code (Opus 5.5)
- **Found by:** R3

## What happens

A popup opened from a layer-shell popup (a submenu of a tam-dock or tray
menu) never appears, and the client waits for a configure that never
comes. Nested popups of ordinary windows do appear, but at the wrong
place: each was put at its own geometry relative to the window rather
than to its parent popup. Every first-level window popup was also off by
the border width.

## What should happen

As in wlroots' scene helpers, each popup sits in its parent's tree at its
configured geometry, relative to the parent's window geometry, and gets
its initial configure.

## Steps to reproduce

Open a tray menu that has a submenu and hover the submenu entry.

## Cause

Since the 0.7.31 cutover from wlr_scene, `src/layer.c` handled only
first-level layer popups. The global `xdg_shell.new_popup` handler in
`src/client.c` finds no client for a popup whose chain ends at a layer
surface, so it dropped the popup; wlroots 0.20 does not send the initial
popup configure by itself. `client.c` placed every popup, nested or not,
directly in the client's tree, whose origin is the outer border corner.

## Fix and verification

0.7.47 listens for `new_popup` on each layer popup and builds the child
with the same helper as the first-level popup (`layer_popup_create()`),
in the parent popup's tree and with the same constraint box. Closing a
submenu hands the keyboard back to its parent menu. In `client.c`, a new
`tp_popups` tree sits at the content origin; first-level popups go there
and nested popups go in their parent popup's tree. The full suite passes;
no harness client opens a layer popup yet, so the submenu path was
checked by reading the code. Hardware check on bosgame: still to do.
