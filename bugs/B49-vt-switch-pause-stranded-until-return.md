# B49: tam-pane keeps drawing after switching away from its VT

- **Status:** Fixed
- **Severity:** medium
- **Affected versions:** 0.8.24 and 0.8.25 observed; any build where
  tam-pane requests the VT switch through libtam-session
- **Fixed in:** 0.8.26
- **Reported:** 2026-12-11, by Fred Horch

## What happens

After Ctrl+Alt+F2 or F3 from the tam-pane session, the journal logs
`scene commit step failed: commit output state` and `frame commit
failed` on every output, about 6 per second on 0.8.25, until Fred
returns to tty1. Idle power-off also fails (`output-power: cannot set
output ... off`). On each return the KMS backend logs `resume deferred:
DRM master not yet held`, then restores.

## What should happen

tam-pane pauses when logind pauses its session: no painting, no
commits, and no frame callbacks until the session is active again
(B41).

## Steps to reproduce

Switch to another VT with the compositor's Ctrl+Alt+Fn binding, wait
a few seconds, and check the journal. `loginctl show-session` reports
the session inactive while tam-pane keeps committing frames.

## Cause

tam-pane asks logind to switch through `tam_session_switch_vt`, a
blocking `SwitchTo` call. logind pauses the session's devices and sets
`Active=false` before it replies. libtam's reply wait reads those
signals and queues them as session events. tam-pane's session glue
only calls `tam_session_dispatch` when the D-Bus fd becomes readable,
and the socket is empty by then, so the queued pause waited for
logind's next message, which is the return to tty1. Meanwhile
`on_frame` saw an active session, painted and committed to a DRM device
it no longer controlled. On return the stale pause and the resume were
delivered back to back. The same applies to signals read during
`TakeDevice` and `ReleaseDevice` (input hotplug).

The 0.8.25 frame-callback fix (B45) made it visible: visible clients
now redraw on frame callbacks, so the stale session drew steadily
instead of occasionally.

## Fix and verification

After each blocking libtam call (`SwitchTo`, `TakeDevice`,
`ReleaseDevice`), the session glue defers one dispatch on the event
loop, so queued events are delivered on the next pass. The deferral is
cancelled when the session is destroyed.

`test_session_adapter` runs libtam-session against a fake logind on a
socketpair. The fake sends `PauseDevice` and `Active=false` before it
answers `SwitchTo`. Without the fix the session is still active after
the loop pass; with it the session is inactive and one active-change
event fires. Fred confirmed VT switching on the local `0.8.26` build
on 2026-12-12. The compositor journal had no frame commit failures
between session start at 00:09:24 and the check at 00:14:35 EST.

libtam's header promises queued signals are returned by
`tam_session_dispatch` but does not say the fd will not become
readable for them. Callers that wait on the fd must dispatch after
every blocking call.
