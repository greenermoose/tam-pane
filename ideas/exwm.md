# EXWM

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11, hybrid manual (tiling and floating/stacking via Emacs window splits and buffers).
- **Language / config / size:** Emacs Lisp, configured in Emacs Lisp; exact line count not checked via web search.
- **License & status:** GPL-3.0-or-later; active.
- **Foundation / base:** XELB (pure Emacs Lisp X11 protocol binding generated from XCB XML) inside GNU Emacs.
- **Repository:** https://github.com/emacs-exwm/exwm
- **Scope:** Full X11 window manager running inside GNU Emacs, representing X11 application windows natively as Emacs buffers with ICCCM/EWMH compliance, dynamic workspaces, optional RandR, system tray, XIM, and XSETTINGS.

## Ideas worth taking

- **Modal input routing (`line-mode` vs `char-mode`).** `consider`.
  - Distinguishing a mode where shortcuts are captured by the WM/chord layer from a pass-through mode where every keystroke goes directly to the focused client is a clean model for `tam-pane`'s one-handed chord composer/overlay and apps (editors, games, nested sessions) that need unobstructed keys.
- **Uniform surface/object model.** `consider`.
  - Treating every window with the same core verbs (focus, split, move, switch) as internal buffers keeps keyboard workflows consistent. In `tam-pane`, keeping pure layout logic uniform across toplevels achieves the ergonomics without dragging an editor runtime into the compositor.
- **Protocol-generated bindings (XELB pattern).** `reject` (already solved by `libtam`).
  - XELB generates protocol code from XCB XML descriptions. `tam-pane` runs its own Wayland server directly on `libtam` and avoids external runtime dependencies.

## Things to avoid

- **Embedding an editor/Lisp VM as the compositor core.** Running a full single-threaded application runtime (Emacs) as the display server couples window management responsiveness to user extensions and editor pauses. Violates `tam-pane`'s budgeted, non-blocking Lua 5.5 sandbox and energy-first, low-latency C17 compositor design.
- **In-WM desktop services (system tray, wallpaper, XSETTINGS, input method server).** EXWM bundles optional tray, background, XSETTINGS, and XIM modules. `tam-pane` keeps desktop chrome and panels in `tam-dock` (D287).
- **X11-only architecture.** Built strictly on X11/XELB/ICCCM/EWMH/RandR; `tam-pane` is Wayland-only with no XWayland.

## Where to look

- Repository: https://github.com/emacs-exwm/exwm
- Companion protocol binding: XELB (`emacs-exwm/xelb`, cited in EXWM README)
