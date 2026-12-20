# B54. Copy does nothing while an input method is running

- **Status** Fix available
- **Severity** high
- **Affected version** 0.8.44
- **Fixed in** 0.8.46
- **Reported** 2026-12-20 by Fred Horch

## Reproduction

Run tam-input, select text in tam-last and press Meta+C. The text should
reach the clipboard. Instead the clipboard keeps its old contents and no
error appears.

## Cause and fix

A client may set the clipboard only with the serial of recent input. The
compositor records the serial of each key it sends, but 0.8.44 added a
second way to send keys: those the input method returns. That path did
not record them, so the compositor refused the copy without a message.
tam-input holds the keyboard whenever a text field is active, so every
key in tam-last took that path.

All keys sent to a client now go through one function that records the
serial. This also covers popups opened from the keyboard, which check
the same kind of serial. The wire IME test sets the clipboard with a
returned key.

Fred confirmed the fix on bosgame on 2026-12-20: Meta+C copies from
tam-last on the 0.8.46 development build with tam-input running.
