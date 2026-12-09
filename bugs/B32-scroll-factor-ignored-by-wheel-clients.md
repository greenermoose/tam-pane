# B32: scroll_factor and natural_scroll are wrong for wheel clients

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.2.8–0.7.46
- **Fixed in:** 0.7.47
- **Reported:** 2026-12-09, by Claude Code (Opus 5.5)
- **Found by:** R3

## What happens

`scroll_factor` has no effect on wheel scrolling in GTK 4, Qt 6 and
Firefox, which read the high-resolution wheel value (value120) and ignore
the continuous delta. With `natural_scroll`, clients that use the
relative-direction hint (for example to keep natural scrolling for
sliders) see the wrong direction.

## What should happen

Both the delta and the value120 step follow `scroll_factor`, and the
direction hint flips with the values.

## Cause

`on_axis()` in `src/input/pointer.c` scaled `delta` only and passed
`relative_direction` unchanged after negating the values.

## Fix and verification

0.7.47 scales value120 by `scroll_factor` (rounded) and flips the
relative direction when natural scroll is on. The full suite passes.
Hardware check on bosgame: still to do.
