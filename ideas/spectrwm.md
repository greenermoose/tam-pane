# spectrwm

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11, dynamic (vertical/horizontal master-stack, max/monocle, floating, and centered modes).
- **Language / config / size:** C, plain-text config (`~/.config/spectrwm/spectrwm.conf` or `/etc/spectrwm.conf`) with runtime reload; exact line count not checked via web search.
- **License & status:** ISC License; active.
- **Foundation / base:** XCB (`libxcb`, `xcb-util`, `xcb-util-wm`, `xcb-util-keysyms`, `xcb-util-randr`, `xcb-xinput`, `xcb-xtest`), plus Xlib/Xft/fontconfig.
- **Repository:** https://github.com/conformal/spectrwm
- **Scope:** Lightweight, sane-defaults dynamic tiling window manager (formerly `scrotwm`) aimed at offering `dwm`/`xmonad`-style workflows without requiring code edits or recompilation.

## Ideas worth taking

- **Explicit user-defined quirks/rules (`quirk[Class:instance:name]`).** `consider`.
  - Window rules match class, instance, and title cleanly with composable flags (`FLOAT`, `FULLSCREEN`, `TRANSSZ`, `WS[n]`, `ANYWHERE`) to handle misbehaving dialogs and transient sizes predictably. Worth checking as a clear mental model for Lua rule matching documentation in `tam-pane`.
- **Per-workspace initial layout/stack configuration.** `adopt` (already in `tam-pane 0.8.42`).
  - `ws[idx]:master_grow:master_add:stack_inc:always_raise:stack_mode` lets each workspace start with its own layout parameters. `tam-pane 0.8.42` already remembers its 4 layouts (`dwindle`, `master`, `scroller`, `monocle`) per tag.
- **Multi-column/row stack area counts (`stack_inc` / `stack_dec`).** `consider`.
  - Beyond `master_add` (more master windows), adjusting how many columns or rows divide the stack area helps very wide or tall monitors without adding a brand-new layout mode.
- **Virtual screen regions (`region` / `screen[idx]:WxH+X+Y`).** `reject`.
  - Carving one physical display into multiple independent X11 regions adds overlap/edge cases on Wayland. `tam-pane 0.8.42` handles multi-display workflows via 9 tags with Set/Mirror/Omarchy modes and `scroller`.
- **In-place restart preserving window state.** `consider`.
  - `spectrwm` can restart itself without dropping windows. For `tam-pane`, live Lua reload already covers config changes without restarting the Wayland server, so full compositor exec-restart is only worth revisiting if a zero-downtime binary upgrade is ever needed.

## Things to avoid

- **Built-in status bar and `bar_action` script streaming.** `spectrwm` embeds a configurable status bar (`bar_enabled`, `bar_format`, `bar_action` executing external scripts). `tam-pane` keeps bars, menus, and panels out of the compositor in `tam-dock` (D287).
- **X11/XCB and `libXft` coupling.** Tied directly to X11/RandR/Xft (`spectrwm.c`, `linux/Makefile`), incompatible with `tam-pane`'s standalone Wayland stack on `libtam` + Mesa + direct `libinput` (no XWayland).
- **Single-file monolith (`spectrwm.c`).** Putting event handling, layout math, config parsing, and bar drawing into one large C file conflicts with `tam-pane`'s small single-purpose module (`<= ~800` lines) and pure-layout rules.

## Where to look

- Repository: https://github.com/conformal/spectrwm
- Core source and Linux build: `spectrwm.c`, `linux/Makefile` (from search results)
- Configuration docs/file: `spectrwm.conf` (manpage / `quirk[...]`, `ws[...]`, `region` options)
