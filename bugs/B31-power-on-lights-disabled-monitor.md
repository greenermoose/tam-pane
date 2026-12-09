# B31: A power-on request lights a monitor the user disabled

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.4.12–0.7.46
- **Fixed in:** 0.7.47
- **Reported:** 2026-12-09, by Claude Code (Opus 5.5)
- **Found by:** R3

## What happens

A `zwlr_output_power_v1.set_mode(on)` request, or idle wake, commits
`enabled=true` on an output that the user disabled through output
management. The monitor lights up with a black screen outside the layout.

## What should happen

Power state does not change layout. A disabled monitor stays off until
output management enables it.

## Cause

`set_power()` in `src/output_power.c` does not check `m->disabled`.

## Fix and verification

0.7.47 refuses power-on for a disabled monitor and logs it. The full
suite passes.
