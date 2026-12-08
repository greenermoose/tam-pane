# B17: Page flip fails busy after another output's modeset

- **Status:** Fix available
- **Severity:** low
- **Affected versions:** 0.5.2 to 0.7.14 (tam KMS backend); seen on
  0.7.10
- **Fixed in:** 0.7.15
- **Reported:** 2026-12-07, by Claude, while recovering B16
- **Found by:** Claude, on bosgame

## What happens

Turning DP-2 off and on (2026-12-07 22:48:37, current boot) logged two
`tam_kms: pageflip commit failed: errno=16` (EBUSY) lines for
HDMI-A-1 and one `output HDMI-A-1: frame commit failed`. HDMI-A-1 went
on flipping by itself afterwards. The same error on DP-1 at 21:51:40,
after a VT switch, may share the cause.

## What should happen

A modeset of one output does not make another output's next page flip
fail, and no buffer is freed while it is on screen.

## Steps to reproduce

With three outputs drawing, turn one off and on with
`tam-pane msg dispatch dpms`, then read `journalctl --user -t tam-pane`
for `errno=16`. It needs another output to have a page flip in flight
at that moment, so it does not happen every time.
`tests/test_kms_backend.c` reproduces it deterministically.

## Cause

Any modeset commits every output in one synchronous kernel commit
(`tp_kms_test_or_commit`, whole-device path). For an output with a page
flip in flight, the kernel waits for that flip, and its event is still
delivered afterwards. The backend then:

1. cleared `flip_pending` and queued an idle frame, so the output drew
   and submitted its next flip at once, and
2. matched the late event to an output by CRTC and treated it as
   completing that next flip. Every flip on an output carried the same
   kernel user data (the connector id), so nothing told the two apart.

On the stale event it promoted a buffer not yet on screen to the front,
freed the buffer the screen was showing, and sent a second frame. That
frame's page flip met the real flip still in flight: EBUSY. The modeset
also scanned out the older front buffer instead of the flip's newer
one, so one frame of content went backwards.

## Fix and verification

0.7.15, `src/backend/kms_state.c`:

- Each page flip carries a serial; the kernel user data is
  `connector id << 32 | serial`. `tp_kms_on_flip` finds the output by
  connector and drops any event whose serial is not the flip in flight.
  The CRTC lookup (`tp_kms_find_output_by_crtc`) is gone, so a modeset
  that moves an output to another CRTC cannot misroute an event either.
- A modeset scans out the buffer of a flip in flight, then makes it the
  front buffer and reports that flip presented (`supersede_flip`). An
  output the modeset turns off reports it discarded.

Regression test: `tests/test_kms_backend.c` (B17 block): a flip in
flight on one output, a modeset of another, the next flip, then the
stale event, which must add no frame and free no buffer. On 0.7.14 the
test fails: both flips carried the same user data. Clean under ASan and
UBSan; full `make test` passed.

Still to check: a build Fred runs, turning an output off and on while
the others draw, with no `errno=16` in the journal.
