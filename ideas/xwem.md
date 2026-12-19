# XWEM

*Starter notes from known design and CSV metadata; no verified public Git repository (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; hybrid/manual tiling inside XEmacs/SXEmacs.
- **Language / config / size:** Emacs Lisp; own Xlib implementation in Emacs Lisp; size not measured.
- **License & status:** GPL (commonly GPL-2.0-or-later in XEmacs packaging; exact repo COPYING not read); historical (2.1, 2005).
- **Foundation / base:** XEmacs/SXEmacs + pure Emacs Lisp X11 protocol layer.
- **Repository:** No verified active Git repo (historical page `http://www.nongnu.org/xwem/`).
- **Scope:** Running XEmacs itself as the X11 window manager — spiritual predecessor to `EXWM`.

## Ideas worth taking

- **Unified editor/WM chord ergonomics.** `adopt` (already inspired `tam-pane 0.8.42`'s chord composer, which gives consistent prefix/chord control without embedding the compositor inside an editor).
- **Hosting the entire window manager inside an editor VM.** `reject` Ties display server stability, input latency, and GPU scheduling to a single-threaded Lisp runtime.

## Things to avoid

- **Single-threaded editor runtime as compositor.** Any blocking editor command, GC pause, or Lisp error freezes the whole graphical session — the opposite of `tam-pane`'s small, predictable C17 core.

## Where to look

- `http://www.nongnu.org/xwem/` (historical project page; no verified active repository).
