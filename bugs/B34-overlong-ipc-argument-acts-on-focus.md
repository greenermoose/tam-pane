# B34: A too-long optional IPC argument acts on the focused window

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.7.46
- **Fixed in:** 0.7.47
- **Reported:** 2026-12-09, by Claude Code (Opus 5.5)
- **Found by:** R3

## What happens

`tam-pane msg dispatch close <a window ID longer than the buffer>`
closes the focused window instead of failing. The same happens for
`center`, `raise`, `pin`, `float`, `resize`, `tag view` and
`keyboard next`, and `subscribe` drops the too-long event name.

## What should happen

A too-long argument is an error, and the reply is `ERR`.

## Cause

Since B24, `next_token()` returns false for a token that does not fit,
instead of truncating it. Callers with an optional argument read false
as "no argument".

## Fix and verification

0.7.47 adds `opt_token()`, which tells "none" from "too long", and every
optional argument goes through it; `subscribe` fails on leftover text.
`test_ipc` checks seven verbs and `subscribe` with a 299-byte argument,
and that the argument-free forms still parse.
