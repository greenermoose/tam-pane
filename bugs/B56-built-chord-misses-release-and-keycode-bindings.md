# B56: A built chord misses release bindings and code:N bindings

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.8.54 and earlier.
- **Fixed in:** 0.8.55
- **Reported:** 2026-12-24
- **Found by:** Planning KB03, by reading the code.

## What happens

A macro binds on key release. Held, it runs. Built one key at a time and
finished with Caps Lock, it does not run, and the chord goes to the
application. A `code:N` binding is missed the same way. The menu runs both.

## Cause

A finished built chord looked up a press binding with keycode 0.

## Fix and verification

The lookup uses the key's real keycode, a press binding first and a release
binding second, and runs one. Headless input tests run a release binding
and a `code:N` binding once each by held chord, built chord and menu. They
failed for the built chord before the fix.

A held release binding with no press partner is now dropped when keyboard
focus moves before the key-up, so a macro cannot paste into another window.
A press and release pair on one key, such as dictation, still finishes.
Fred has not tried 0.8.55.
