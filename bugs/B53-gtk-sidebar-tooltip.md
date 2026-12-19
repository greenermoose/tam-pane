# B53. GTK file chooser disappears when a sidebar tooltip opens

- **Status** Fix available
- **Severity** high
- **Affected version** 0.8.42
- **Fixed in** 0.8.43
- **Reported** 2026-12-19 by Fred Horch

## Reproduction

Open Save As in Chromium, select Downloads in the sidebar and leave
the pointer there. The dialog should stay open. Instead the GTK portal
exits with Wayland error 71 when the tooltip appears.

## Cause and fix

A standalone GTK 3 chooser reproduced the disconnect. Its tooltip used
a 214 by 47 popup with anchor rectangle (-4, 85, 175, 44). The left
four pixels fell outside the parent window geometry. The compositor
sent xdg_wm_base error 5, invalid popup placement, ending the connection.

Use the intersection with the parent for initial placement and explicit
repositioning. Reject empty intersections. Keep the original rules for
parent resizes. The native shell test covers the GTK example, all four
edges, large coordinates and fully outside rectangles. The same GTK
chooser received popup configure events and stayed open on 0.8.43.
