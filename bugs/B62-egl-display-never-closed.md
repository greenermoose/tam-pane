# B62: The EGL display is never closed

- **Status:** Fix available
- **Severity:** low
- **Affected versions:** 0.9.16 and earlier
- **Fixed in:** 0.9.17; not installed yet
- **Reported:** 2026-12-28, in W201: `make SANITIZE=1 test` fails on leaks

## What happens

tam-pane never closes the EGL display it draws through. The leak checker
reports up to 175 KB allocated inside Mesa's `eglInitialize`, in every test
that draws. This looked like a leak in Mesa, and several work records
suppressed it as one.

A session loses this memory once, at exit. The worse effect was on testing:
the leak checker was turned off, so it could not find other leaks.

## What should happen

The display closes when the last renderer that uses it is destroyed.

## Steps to reproduce

Run `build/tests/test_egl_display` against 0.9.16. It fails with or without
a leak checker. `make SANITIZE=1 test` shows the leaks themselves.

## Cause

`tp_egl_destroy` called `eglTerminate` only when EGL offers
`EGL_KHR_display_reference`. Mesa 26.3.1 does not.

Calling it every time would be wrong. EGL gives everyone in a process the
same display for the same device, and `eglTerminate` ends it for all of them.
After a graphics reset the new renderer is created before the old one is
destroyed, so destroying the old one would leave the new one unable to draw.

Leaving it open had a second risk. A GBM display is known by the address of
its GBM device. A new device at the address of a destroyed one got the
display of the old one.

## Fix and verification

`src/backend/egl_platform.c` counts the users of each open display and
terminates it after the last, before it destroys the GBM device.

`test_egl_display` replaces a renderer twice, draws with each, and checks
that the display stays open until the last one goes and can be opened again.
It does this without a device and on the GPU. It fails on 0.9.16 and passes
on 0.9.17. The simulated graphics resets in `make test` pass.
