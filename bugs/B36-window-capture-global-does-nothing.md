# B36: The window-capture global is offered but does nothing

- **Status:** Fix available
- **Severity:** low
- **Affected versions:** 0.7.44–0.7.46
- **Fixed in:** 0.7.47
- **Reported:** 2026-12-09, by Claude Code (Opus 5.5)
- **Found by:** R3

## What happens

Capture tools are offered
`ext_foreign_toplevel_image_capture_source_manager_v1`, but a request
for a window source gets no source, so window capture fails without an
error the tool can report.

## What should happen

A global that cannot work is not offered, so tools fall back to output
capture.

## Cause

The scene-node capture source retired with wlr_scene in 0.7.44. The
request handler in `src/capture.c` became empty, and the per-client
capture source fields were never set.

## Fix and verification

0.7.47 no longer creates the global and removes the empty handler and
the unused client and server fields. The global stays classified as
privileged, so the window-capture milestone can bring it back.
`test_input_headless` checks that a capture client no longer sees it.
