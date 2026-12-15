# B52: Freed capture state is read when an output or window goes away

- **Status:** Fix available
- **Severity:** high
- **Affected versions:** found in 0.8.39
- **Fixed in:** 0.8.40
- **Reported:** 2026-12-15, by the sanitizer build

## What happens

tam-pane reads freed memory, which can crash the session, when:

- a display is disabled or removed while the pointer is on a dock
  surface there;
- an application destroys a window but keeps and commits its surface.

## Cause

The scene kept its pointer to the screen-capture target of the output or
window after the target was freed. No capture needs to be running.

## Fix and verification

The scene drops the pointer before an output is removed and when a
window goes away. With `SANITIZE=1`, the window case fails in
`test_input_headless` and the output case fails in the tam-twig dock
proof without the fix. Both pass with it.
