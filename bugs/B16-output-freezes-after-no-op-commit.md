# B16: An output freezes after a commit that needs no kernel call

- **Status:** Fix available
- **Severity:** high
- **Affected versions:** 0.5.2 to 0.7.13 (tam KMS backend)
- **Fixed in:** 0.7.14
- **Reported:** 2026-12-07, by Fred ("I'm not able to move my mouse or
  get focus on a window on MSI"; "Its display is frozen. Time shows 22:40
  on MSI but 22:44 on the other two displays")
- **Found by:** Claude, diagnosing Fred's report on bosgame

## What happens

One output stops drawing for good. Its picture, clock included, stays
as it was, so the pointer and focus changes on it cannot be seen. The
other outputs keep working. The compositor logs no commit failure, and
the kernel shows that output's primary plane stuck on one framebuffer
while the others keep flipping.

On bosgame (journal, current boot, 2026-12-07 22:36 to 22:41) it
followed an idle suspend. After resume, `msi-mp161-resume-workaround`
asked for DP-2 at `1920x1080@60` through `tam-pane msg dispatch monitor
mode`, the mode DP-2 already had. The request returned ok, no modeset
was logged, and DP-2 never drew again.

## What should happen

Every successful commit on an enabled output is followed by a frame
event, so the output keeps drawing.

## Steps to reproduce

On a DRM session, ask for the mode an output already has:

    tam-pane msg dispatch monitor mode DP-2 1920x1080@60

A scale-only change (`tam-monitor-scaling`, Meta+/) freezes the output
the same way. `tests/test_kms_backend.c` covers both.

## Cause

The output layer (wlroots' `wlr_output` in 0.7.x) marks an output
frame-pending after every successful commit to an enabled output, and
draws nothing more until the backend sends a frame. It first drops the
fields that did not change, so a request for the current mode reaches
the backend as an empty commit.

`tp_kms_test_or_commit` in `src/backend/kms_state.c` returns true at
once for a commit with no buffer and no gamma change ("pure
compositor-side state"), with no kernel call. No page-flip event
follows, and the backend sent no frame of its own, so the output waited
forever. The short cut came in with commit 1113995 (0.5.2).

## Fix and verification

0.7.14: that path now queues a frame on the next event-loop pass (the
idle source that already answered synchronous modesets, renamed
`frame_idle`), unless a page flip is already in flight to deliver it.
It sends no present event, because nothing new reached the screen. Not
a timer: the idle source runs when the current dispatch pass ends.

Regression test: `tests/test_kms_backend.c`, for a scale-only commit, a
same-mode commit, and a no-op commit while a flip is pending (exactly
one frame). With the new frame call disabled, the test fails at
`!h.outs[0]->frame_pending`.

Live recovery on 0.7.10 without the fix: turn the output off and on
(`tam-pane msg dispatch dpms off DP-2`, then `dpms on DP-2`). The real
modeset sends the missing frame.

Still to check: the fix in a build Fred runs, after a resume where the
MSI workaround runs.
