# B17: Page flip fails busy after another output's modeset

- **Status:** Reported
- **Severity:** low
- **Affected versions:** 0.7.10 (seen); likely every tam KMS build
- **Fixed in:**
- **Reported:** 2026-12-07, by Claude, while recovering B16
- **Found by:** Claude, on bosgame

## What happens

Turning DP-2 off and on (2026-12-07 22:48:37, current boot) logged two
`tam_kms: pageflip commit failed: errno=16` (EBUSY) lines for
HDMI-A-1 and one `output HDMI-A-1: frame commit failed`. HDMI-A-1 went
on flipping by itself afterwards; no frame was lost for long.

## What should happen

A modeset of one output does not make another output's next page flip
fail.

## Steps to reproduce

Not yet reproduced on purpose. With three outputs drawing, turn one off
and on with `tam-pane msg dispatch dpms`, then read
`journalctl --user -t tam-pane` for `errno=16`.

## Cause

Not yet known. A modeset commits every output in one synchronous kernel
commit (`tp_kms_test_or_commit`, whole-device path), then clears
`flip_pending` and queues an idle frame for each output. A flip that
was already in flight on another output may still be completing in the
kernel when that output's next page flip arrives. Compare how the
retired wlroots DRM backend waited for a pending flip before a modeset.

## Fix and verification
