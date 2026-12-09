# PR03: Backend registry replaces multi-backend (0.7.56)

- **Date:** 2026-12-09
- **Builds:** tam-pane 0.7.55 (`f39d685`, multi-backend) vs tam-pane
  0.7.56 on `dev` (`cc61811` tp_buffer/tp_output, `d79e3af` registry;
  records commit follows)
- **Tool:** `nm -u build/tam-pane`, `tests/test_tp_backend`
- **Source:** local build and unit suites on the development
  workstation; no live-session (bosgame) run yet

## Summary

0.7.56 retires `wlr_multi_backend` and `wlr_backend_autocreate`:
`nm -u` goes from three retired symbols to zero (gated in
`make test-retirement`). Grouped output test/commit no longer
allocates or sorts per call, DRM-fd queries no longer scan child
backends, and buffer attribute getters run once per resolve instead
of per use. No startup or frame-time delta is claimed: none was
measured A/B in this slice.

## Results

| Check | 0.7.55 | 0.7.56 |
| --- | --- | --- |
| `nm -u` multi/autocreate symbols | `wlr_backend_autocreate`, `wlr_multi_backend_add`, `wlr_multi_backend_create` present | zero (gate fails the build if any return) |
| Grouped commit allocation | `malloc` + `qsort` + array copy per call (wlroots `backend/multi/backend.c`) | fixed stack array, one pass, zero heap |
| `get_drm_fd` | linear scan of multi-backend children | cached int per registry entry |
| Nested SHM buffer setup | `wlr_buffer_get_shm` twice per new buffer | one `tp_buffer_resolve` per test/check path |
| `test_tp_backend` | did not exist | 71 checks, 0 failed |

## Observations

The wins are structural, read from the wlroots source and the new
code, not stopwatch measurements. The multi-backend commit path ran
on every output-management apply and test; the registry path runs
the same backend calls in registration order with no copy. Buffer
imports (EGL, KMS framebuffer, nested SHM) called virtual getters
whose results cannot change for a buffer's lifetime; resolving once
into a stack value removes those calls from per-frame territory.

## Limits

- No live bosgame session, startup timing, or frame-cost measurement
  was taken for 0.7.56 in this slice; hardware acceptance is pending
  Fred's trial. Session-launch numbers comparable to PR01/PR02 still
  need a bosgame run.
- Output-management applies are rare (mode and enable changes), so
  the commit-path saving matters for correctness and simplicity more
  than for steady-state frame rate. The steady-state savings are the
  removed getter calls on buffer import paths.
- `readelf -d` is unchanged: wlroots stays linked for protocols and
  buffers until 0.8.16.
