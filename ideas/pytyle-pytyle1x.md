# PyTyle / pytyle1x

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** Borderline — manual/master-slave tiling overlay inspired by XMonad, running on top of an existing EWMH-compliant X11 WM (Openbox, Xfwm4, Fluxbox).
- **Language, config & size:** Python (Python 3 port for `pytyle1x`); exact config format and size not verified.
- **License & status:** GPL-3.0-or-later (reported for `pytyle1x`); archived / legacy / unmaintained.
- **Foundation/base:** X11/EWMH hints (requires another stacking WM underneath; CSV lists `zehkira/pytyle1x`, search also notes `programical` history — exact fork lineage not verified).
- **Repository:** `https://github.com/zehkira/pytyle1x`
- **Scope:** Historical tiling add-on overlay, not a standalone window manager.

## Ideas worth taking

- **Master-stack ergonomics borrowed from XMonad.** `adopt` — already present natively in `tam-pane 0.8.42` as the `master` layout.
- **Overlaying tiling onto a separate EWMH WM.** `reject` — inherently fragile because two processes fight over window geometry and focus.

## Things to avoid

- **Python + X11/EWMH overlay architecture.** Unmaintained legacy pattern; incompatible with `tam-pane`'s direct Wayland compositor ownership and C17/Make stack.
- **GPL-3.0-or-later code reuse.** Historical reference only.

## Where to look

- `https://github.com/zehkira/pytyle1x` — historical README and EWMH overlay caveats.
