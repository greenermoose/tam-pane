# euclid-wm

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; hybrid manual/automatic no-gap tiling organized into linear views and tracks, with **no floating layer**.
- **Language / config / size:** C (~91% of repo); plain text configuration, vim-style keybindings.
- **License & status:** BSD 3-Clause License; dormant historical export from Google Code (`code.google.com/p/euclid-wm`).
- **Foundation / base:** Standalone Xlib-based X11 window manager.
- **Repository:** <https://github.com/wmdiem/euclid-wm>
- **Scope:** Keyboard-only tiling WM with a per-view minimized/unmapped window stack instead of a taskbar.

## Ideas worth taking

- **Per-view minimized window stack.** `consider`. Instead of cluttering a workspace or requiring a taskbar, hidden/unmapped windows go onto a per-view stack navigable by keyboard. Worth comparing against `tam-pane`'s existing floating scratchpad and 9-tag Set/Mirror/Omarchy model.
- **Vim-directional keyboard focus/movement across a grid.** `adopt` (fits `tam-pane 0.8.42`'s chord composer and keyboard-first workflow). Consistent directional bindings lower cognitive load across layouts.
- **Enforced no-gap fill semantics.** `consider` as an optional gapless mode. Zero-gap tiling maximizes usable screen space on laptops, though `tam-pane` supports configurable presentation.

## Things to avoid

- **Removing the floating layer altogether.** `tam-pane 0.8.42` intentionally provides a floating scratchpad and handles dialog/utility surfaces cleanly.
- **Taskbar-less discoverability.** Hiding minimized windows solely in an invisible stack breaks glanceability; `tam-dock` handles status and visibility separately.
- **Linear-only workspace model.** Less flexible than `tam-pane`'s 9 tags (Set/Mirror/Omarchy).

## Where to look

- <https://github.com/wmdiem/euclid-wm>
