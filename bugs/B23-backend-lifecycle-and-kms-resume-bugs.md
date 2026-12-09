# B23: Backend teardown/disconnect guards and KMS resume/test bugs

- **Status:** Fix available
- **Severity:** high
- **Affected versions:** 0.5.4–0.7.45
- **Fixed in:** 0.7.46
- **Reported:** 2026-12-09, by code review
- **Found by:** 0.7.46 codebase audit

## What happens

1. KMS (`src/backend/kms_state.c`, `kms_backend.c`):
   - `attempt_resume_restore()` stages monitors unplugged during VT pause,
     causing whole-device restore failure and destruction of all outputs.
   - R4 fallback to preferred mode during resume does not promote the new
     mode blob or dimensions to live output state.
   - Pageflip submit overwrote `front_fourcc`/`front_w`/`front_h` before
     the flip completed.
   - Whole-device `test()` returned early on the first bufferless output.
   - `backend_start()` set `started = true` before snapshot read succeeded.
2. Session / nested / headless / input backends:
   - `session.c`: `on_tam_session_readable()` could UAF `impl` or emit
     `events.destroy` twice on disconnect.
   - `nested.c`: NULL deref in `add_output` error path (uninitialized
     `output->link`) and `output_test` (`state->buffer == NULL`), missing
     `destroying` guard, `shm_formats` leak on error.
   - `headless.c`: `frame_delay == 0` disarmed timer above 1000 Hz,
     disable did not disarm timer/present idle, missing `destroying` guard.
   - `input_backend.c` & `input_uevent.c`: missing `destroying` guard and
     `loop_destroy` listener, `on_resume_idle` dereferenced `b` before
     NULL check, and `tp_input_uevent_read()` stopped draining on the
     first non-input netlink message.

## What should happen

KMS resume skips disconnected connectors and promotes fallback modes;
pending flip metadata only promotes to front on flip completion; all
backends guard destruction cleanly and drain non-matching uevents.

## Steps to reproduce

Unplug a monitor while switched to another VT and switch back; or hotplug
a USB input device generating non-input uevents before `input/eventN`.

## Cause

State promotion and teardown edge cases across `src/backend/`.

## Fix and verification

Fixed in `0.7.46` across `src/backend/kms_*.c`, `session.c`, `nested.c`,
`headless.c`, `input_backend.c`, and `input_uevent.c`. Verified with
`make test`.
