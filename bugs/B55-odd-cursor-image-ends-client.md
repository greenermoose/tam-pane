# B55. A program is disconnected over the size of its pointer image

- **Status** Fix available
- **Severity** critical
- **Affected version** 0.8.51
- **Fixed in** 0.8.52
- **Reported** 2026-12-23, found while Fred tried a web page in Chromium

## Reproduction

On an output at scale 1.25, open a page in Chromium that sets its own
pointer image and move the pointer over it. The pointer should change.
Instead Chromium crashed, with this in its output:

    wl_surface#34: error 2: buffer extent is not divisible by scale

## Cause and fix

Wayland says the size of an image must divide evenly by its scale.
Chromium sent a pointer image that did not. The compositor answered with
a protocol error, which ends the whole program and not only the pointer.

wlroots allows such an image on a pointer surface, and on a surface that
has no role yet, because the image may come before the request that makes
the surface a pointer. tam-pane now does the same and rounds the size
down. Every other surface still gets the error. The native seat test
covers an image sent before that request, one sent after it, a
one-pixel image and an ordinary surface. 0.8.51 fails it with the error
above.

Fred confirmed the fix on bosgame on 2026-12-23. On a test page in
Chromium at scale 1.25, the window stayed open and all six pointer images
showed. The Wayland log has ten commits of images at 27x27, 50x61 and
43x35 with scale 2, which 0.8.51 refused.
