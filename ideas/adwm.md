# adwm

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11, dynamic/hybrid (master/stack left/right, monocle, grid, and full floating/stacking with cascading placement).
- **Language / config / size:** C; configured via runtime RC files (`adwmrc`, alongside GNU Autotools build headers); exact line count not checked via web search.
- **License & status:** GPL-3.0 (`COPYING`, rewritten from MIT-licensed `echinus`/`dwm` ancestors); active (status per CSV; recent commit date not checked).
- **Foundation / base:** Xlib with heavy X11 extension stack (`libXft`, `libXrandr`, `libXinerama`, `libXpm`, `libXcomposite`, `libXdamage`, `startup-notification`).
- **Repository:** https://github.com/bbidulock/adwm
- **Scope:** "Advanced dynamic window manager" forked from `echinus` (`dwm` lineage) within the author's XDE ecosystem, emphasizing full EWMH/NetWM, WMH, MWMH (Motif/CDE), and ICCCM 2.0 compliance plus pixmap-themed title bars and buttons.

## Ideas worth taking

- **Drag-and-swap tiled window reordering.** `consider`.
  - Supporting direct pointer drag-and-swap between tiled slots (similar to `wmii`/`spectrwm`) alongside keyboard reordering gives mouse-heavy moments predictable behavior without switching windows to floating.
- **Smart cascading placement for floating windows.** `consider`.
  - When several floating windows open without explicit coordinates, cascading their initial positions keeps them discoverable instead of stacking invisibly on top of each other.
- **Per-monitor layout modes.** `adopt` (already in `tam-pane 0.8.42`).
  - `adwm` tracks master/stack, monocle, grid, and floating per monitor. `tam-pane 0.8.42` remembers its 4 layouts (`dwindle`, `master`, `scroller`, `monocle`) per tag across displays.

## Things to avoid

- **Heavy legacy X11 standards and extension surface.** Full MWMH/CDE, WinWM, ICCCM 2.0, Xpm, Xcomposite, Xdamage, and startup-notification compatibility carries huge edge-case complexity that does not exist in `tam-pane`'s Wayland-only `libtam` stack (no XWayland).
- **Server-side pixmap-themed title bars and multi-state buttons.** Hovered/toggled/pressed/focused/unfocused pixmaps with per-button mouse gestures belong outside a minimal tiling compositor (and raise idle/redraw complexity against `tam-pane`'s energy-first design).
- **GNU Autotools build system (`autogen.sh` / `configure`).** Conflicts with `tam-pane`'s plain Make discipline.

## Where to look

- Repository: https://github.com/bbidulock/adwm
- Related XDE ecosystem packages cited in search results: `xde-styles`, `xde-theme`, `xdg-launch`, `xde-ctools`, `xde-session`
- Config: `adwmrc`
