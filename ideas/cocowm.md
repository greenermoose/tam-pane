# cocowm

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic column-based tiling ("Column Commander Window Manager"), inspired by Plan 9's `acme` editor.
- **Language / config / size:** C; config format unverified.
- **License & status:** ISC License (consistent with author `tleino`'s repos; verify inside repo before copying code); status unknown.
- **Foundation / base:** X11 window manager by Tommi Leino (`tleino`).
- **Repository:** <https://github.com/tleino/cocowm>
- **Scope:** Minimalist Plan 9 `acme`-inspired column WM.

## Ideas worth taking

- **Explicit column model (`acme` lineage).** `adopt` (concept already represented in `tam-pane 0.8.42`'s `scroller` layout). Grouping windows into vertical columns with predictable widths suits widescreen monitors and keeps navigation linear and calm.
- **Minimalist C + ISC ethos.** `adopt` in spirit (matches `tam-pane`'s small-module C17 discipline).

## Things to avoid

- **Mouse-chorded `acme` controls as the sole workflow.** Great in `acme`, less universal than `tam-pane`'s keyboard-first chord composer plus direct pointer support.
- **Unverified assumptions about source details.** Check repo directly before citing specific mechanics or config syntax.

## Where to look

- <https://github.com/tleino/cocowm>
