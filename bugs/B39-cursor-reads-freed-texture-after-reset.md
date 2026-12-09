# B39: Cursor holder reads a freed texture struct after GPU reset

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.7.51
- **Fixed in:** 0.7.52
- **Reported:** 2026-12-09, by Muse Code (muse-ember-1.1)
- **Found by:** 0.7.52 wlroots audit

## What happens

The per-output cursor decides whether its cached texture belongs to a
stale renderer by reading `texture->renderer`. Renderer teardown frees
texture wrappers, so after a GPU reset that read touches freed heap.
It usually returns the old pointer by luck; if the block is reused,
the comparison can go either way (destroy into a dead renderer, or
paint a dead texture).

## What should happen

Holders judge staleness from a renderer pointer they stored
themselves at acquire time, never by dereferencing the wrapper after
its renderer may be gone.

## Cause

Our per-buffer texture cache (0.7.51) returns one shared wrapper to
every caller, unlike wlroots' per-call wrappers. The cursor's
stale-check was written against the wrapper's own field.

## Fix and verification

0.7.52 records `texture_renderer` in the cursor output slot at acquire
time and compares that in both release paths. `test_cursor` (49 checks)
stays green. The shared-wrapper ownership contract is documented in
`src/backend/egl_internal.h`.
