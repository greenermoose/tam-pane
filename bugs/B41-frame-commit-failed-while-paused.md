# B41: "Frame commit failed" fires for every output while the session is paused

- **Status:** Fix available
- **Severity:** low
- **Affected versions:** 0.7.47–0.7.51 (dev)
- **Fixed in:** 0.7.52
- **Reported:** 2026-12-09, by Fred Horch
- **Found by:** 0.7.52 tam-egl trial journal review

## What happens

Switching to another VT (or suspending) makes every output log
`frame commit failed (1 since last report)` shortly after the switch,
and a longer absence logs bursts of dozens per output. The same lines
appear 13–82 seconds after some logins. Nothing is visibly wrong on
return; the screen repaints correctly.

## What should happen

While the seat is paused, the compositor does not paint or commit at
all. There is nothing to warn about: the KMS backend is obliged to
refuse device access while paused (R5 in `src/backend/kms_state.c`).

## Cause

Output frame events keep arriving while the session is inactive.
`on_frame` in `src/monitor.c` painted and committed anyway.
`tp_kms_test_or_commit` then returned false silently at its
`!b->active` check, `tp_scene_commit_output` propagated false, and
`scene_commit` counted and warned it as a failure — once per output
for a brief VT switch, in bursts for a long one. Most "shortly after
login" occurrences are brief VT switches right after login. The
aggregate warning carried no failing-step information, which hid this
for months of journal lines.

Instrumented reproduction (2026-12-09, bosgame): VT switch away at
08:17:29 produced `scene commit step failed: commit output state`
plus one failure per output; while away, counts grew by ~45–50 per
output per 10 s; one `pageflip commit failed: errno=16 (EBUSY)` at
08:17:31 as the resume restore raced the first post-resume flip. That
single EBUSY frame is dropped and repainted whole on the next frame;
it is transition noise, not corruption.

## Fix and verification

0.7.52 gates `on_frame` on `tp_session_is_active`: while paused,
paint, commit, and frame-done are skipped and damage stays in the
rings for the resume repaint. The step-tagged logging added during
diagnosis stays, rate-limited, so any future real commit failure
names its step. Verified by `make test` and a live VT-switch cycle
on bosgame (session from 08:56:47 EST): zero `frame commit failed`
lines while away; on return, two `resume deferred: DRM master not
yet held` retries (08:57:46 and :50, after the VT2 session logged
out at :44) recovered cleanly with input flowing by 08:57:55.
