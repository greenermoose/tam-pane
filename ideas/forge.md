# Forge

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** GNOME Shell extension (Wayland + X11); `i3`/Sway-style tree containers with horizontal/vertical splits, Vim-like keybindings, drag-and-drop tiling, smart gaps, and floating windows.
- **Language / config / size:** JavaScript (GJS) / GNOME Shell extension API; exact SLOC not verified via search.
- **License & status:** GPL-3.0-or-later (some distributions note MIT-licensed subcomponents); upstream is largely unmaintained / seeking a maintainer (briefly archived, then unarchived for community interaction/forks), with newer GNOME releases requiring community forks.
- **Foundation / base:** GNOME Shell / Mutter (not a standalone compositor).
- **Repository:** https://github.com/forge-ext/forge
- **Scope:** Dynamic container-tree tiler layered on top of GNOME Shell, bringing keyboard-driven splitting, swapping, and focus hints into a desktop environment.

## Ideas worth taking

- **Smart gaps (collapsing gaps when a single window fills the workspace).** `consider`.
  - Reclaiming padding for single-window views complements `tam-pane`'s `monocle` and single-client layouts cleanly if exposed as a simple setting.
- **Visual focus hints and drag-and-drop drop targets.** `consider`.
  - Lightweight border/highlight feedback during focus changes or pointer dragging helps discoverability without animating idle frames.

## Things to avoid

- **Building a full window manager as a host-shell extension.** Forge's maintenance fragility across GNOME Shell releases shows the exact cost of fighting an external compositor's internal API. `tam-pane` owns its own Wayland server on `libtam` with a clean IPC boundary to `tam-dock`.
- **Manual `i3`-style arbitrary container tree management.** `tam-pane 0.8.42` favors 4 predictable, automatic per-tag layouts (`dwindle`, `master`, `scroller`, `monocle`) rather than requiring users to manually manage nested split containers.

## Where to look

- https://github.com/forge-ext/forge (exact internal file paths not verified; note upstream maintenance state)
