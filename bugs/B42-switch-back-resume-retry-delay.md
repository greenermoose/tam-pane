# B42: Switch-back from VT sits black for seconds waiting to retry resume

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.7.52 and earlier (dev)
- **Fixed in:** 0.7.53
- **Reported:** 2026-12-09, by Fred Horch
- **Found by:** B41 live verification VT cycle

## What happens

Switching back from another VT can leave the desktop black or on the
VT2 login for several seconds. The journal shows
`tam_kms: resume deferred: DRM master not yet held` twice, seconds
apart, then clean recovery with no render of the restored desktop
until an unrelated event happens.

## What should happen

Resume retries promptly and on its own schedule until DRM master is
held and the restore modeset completes: switch-back latency should
be bounded by the master grant plus a short retry interval, never by
waiting for the next coincidental frame or commit.

## Cause

Two stacked defects in `src/backend/kms_state.c` resume handling:

1. Nothing in the logind session stack ever takes DRM master on
   resume. The kernel grants master automatically when an unowned
   card is opened (startup works), but after a VT switch the
   already-open fd is never re-granted automatically. Session
   compositors normally call `DRM_IOCTL_SET_MASTER` on resume
   (libseat does); our `tp_kms_ops` had no such operation. In the
   observed cycle the probe stayed false at 08:57:46 and 08:57:50
   and master arrived only seconds of logind/kernel sequencing
   later (after the VT2 session logout at 08:57:44).
2. `attempt_resume_restore` defers while not master and then
   returns with nothing armed. Retries happened only on the
   one-shot resume idle (already spent) and on the next
   `tp_kms_test_or_commit` call. Commit attempts in that window
   are rare: frame events stop while the VT is inactive, and
   nothing schedules new damage on return. So even after the
   grant landed, recovery waited for a coincidental event.

## Fix and verification

0.7.53 (a) adds a `set_master` KMS op (production:
`DRM_IOCTL_SET_MASTER`, which cannot displace an existing master)
that the resume attempt tries before deferring, and (b) arms a
100 ms event-loop timer on every resume deferral (not-master,
snapshot refresh failure, restore EACCES), disarmed on completion,
pause, and destroy. So switch-back either takes master in the
first attempt or retries within 100 ms of any grant.
`test_kms_backend` covers the take-master path deterministically;
`make test` green. Live VT cycle on bosgame (2026-12-09 09:10):
return prompt again; journal shows deferrals at 09:10:28 and :33
with restore by ~:34 and no repeated "frame commit failed" bursts
while away. A follow-up adds a restore summary line (attempts,
elapsed, took_master) so the next cycle measures the retry path
directly. One transition frame per output may still log at the
switch instant before the pause gate flips; it repaints whole on
return and is cosmetic.
