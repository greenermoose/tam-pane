# PWM

*Starter notes from known design and CSV metadata; no verified public repository (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; manual tabbed frames (predecessor to `Ion`).
- **Language / config / size:** C; Xlib (per literature; size not measured).
- **License & status:** Dual Clarified Artistic License / GPL-2.0-or-later; historical (1999–2001).
- **Foundation / base:** Xlib.
- **Repository:** Historical; no canonical verified public repository (CSV lists none).
- **Scope:** Tuomo Valkonen's "Personal Window Manager", widely credited as one of the earliest X11 window managers to introduce tabbed frames grouping multiple clients under one frame title bar.

## Ideas worth taking

- **Tabbed frames / grouping multiple windows in one slot.** `consider` `tam-pane 0.8.42` has `monocle` (full-area stack) and `scroller`, but does not use per-frame tab bars. True tabbed containers add titlebar chrome and state complexity — worth weighing only if `monocle` + `tam-dock` indicators feel insufficient.

## Things to avoid

- **Heavy per-window/per-frame titlebar chrome.** Always-drawn tab bars consume vertical space and rendering work, working against `tam-pane`'s minimal decoration and energy-first philosophy.

## Where to look

- Historical; no verified public repository. (Predecessor to `Ion` and community fork `Notion`.)
