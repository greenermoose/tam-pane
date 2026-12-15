# B51: No window has the keyboard after a menu or panel closes

- **Status:** Fix available
- **Severity:** high
- **Affected versions:** found in 0.8.39, native public socket since 0.8.23
- **Fixed in:** 0.8.40
- **Reported:** 2026-12-15, by the dock proof

## What happens

Open the Go menu on one monitor, then click a window on another
monitor. The menu closes, but typing goes nowhere until you click a
window again. The same happens when a panel that takes the keyboard on
click closes while it has it.

## What should happen

The focused window gets the keyboard back.

## Cause

While Go is open, the dock covers the other monitors with surfaces that
catch the click. The click handler asked which surface may have the
keyboard, got Go as the answer, and recorded the clicked surface as the
owner. That surface then closed and left no owner. Nothing returned the
keyboard to the focused window: the fallback ran only on the old
non-native path.

## Fix and verification

A layer surface that may not take the keyboard is no longer recorded.
When the recorded owner is gone or hidden, the focused window gets the
keyboard. `test_input_headless` covers both cases and fails three checks
without the fix. Physical verification is pending.
