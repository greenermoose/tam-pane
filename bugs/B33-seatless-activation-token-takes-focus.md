# B33: Any client can take focus with a seatless activation token

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.2.2–0.7.46
- **Fixed in:** 0.7.47
- **Reported:** 2026-12-09, by Claude Code (Opus 5.5)
- **Found by:** R3

## What happens

Any client can create an xdg-activation token without a seat and serial
and use it at once to take focus and switch tags, even while the user is
typing in another window.

## What should happen

Only a token that comes from a real input event on the seat moves focus.

## Cause

wlroots checks a token's serial only when the token names a seat, so a
seatless token is always valid. `on_request_activate()` in
`src/xdg_activation.c` did not check `token->seat`. tam-pane issues no
tokens of its own.

## Fix and verification

0.7.47 ignores tokens whose seat is not tam-pane's seat and logs the
app ID. `test_input_headless` now checks that a seatless token leaves
focus alone and that a token made from the keyboard-enter serial moves
focus and switches tag.
