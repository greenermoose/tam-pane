# R2: code review of tam-pane 0.7.46

- **Date:** 2026-12-09
- **Reviewer:** GitHub Copilot CLI, Auto
- **Revision:** aaafd60 (dev)
- **Scope:** all first-party code in `src/` and `include/` at 0.7.46,
  with priority on P6 backend seams and lifecycle code, plus existing
  unit and headless tests. Not the vendored Lua, upstream code, or a live
  DRM/hotplug session.

## Summary

The 0.7.46 implementation is substantially stronger than the earlier
review baseline: the latest codebase audit has explicit ownership fixes,
test coverage, and retirement checks for the P6 subsystems. `make test`
passes at this revision. No high-confidence crash or memory bug was
reproduced in this review. The remaining findings are one bounded-table
capacity issue and one maintainability concentration: P6 ownership code
still has several fixed arrays in its hot-plug and scene paths.

## Findings

### 1. Fixed-capacity P6 tables silently lose new devices or outputs (medium)

- **Where:** `src/backend/input_internal.h:14-15`,
  `src/backend/input_backend.c:123-149`,
  `src/backend/input_device.c:43-54`,
  `src/backend/cursor.c:16-17,257-275,396-401,533-545`,
  `src/backend/scene_node.c:1345-1361,1589-1630`
- **What:** Several P6 paths use hard limits of 64 input devices/open
  fds, 32 cursor devices, and 16 output slots. When the limit is reached,
  input, cursor, and surface-output registration is logged and ignored
  rather than growing or returning an explicit, recoverable server error.
  A surface spanning more than 16 visible outputs can therefore miss
  enter/leave, fractional-scale, or frame-done tracking after the 16th
  output. Likewise, an input or cursor table overflow leaves a real
  device functional in its lower wlroots bridge but absent from the
  tam-pane-owned dispatch state.
- **Evidence:** The limits are local, compile-time constants and each
  slot-allocation path returns after "table full." The scan and surface
  paths do not expose truncation as an error. `make test` passes, but
  the suite has no test that exceeds these constants or verifies behavior
  with 17+ simultaneous outputs or 33+ pointer devices.
- **Fix:** Replace fixed device/output arrays with growable lists or,
  if fixed bounds are intentional for this architecture, document and
  enforce the bound before a partially functional state is published.
  Add one unit or headless test per dynamic collection that proves
  growth, overflow, teardown, and stable ordering. A growable list
  should remain allocation-bounded where practical and must remove all
  linked listeners before freeing.
- **Status:** scene part fixed in 4f94c6f (0.7.47, R3 R1): output
  membership is a list with no cap. The input and cursor tables stay
  fixed until 0.7.55, with their bounds documented in the code.

### 2. Scene-node tracking combines protocol state and several independent
  lifecycle machines (low)

- **Where:** `src/backend/scene_node.c` (especially output membership,
  surface watches, binds, listeners, and interior chains)
- **What:** The scene node implementation owns a surface track registry,
  per-output destroy listeners, buffer/watch structures, surface binds,
  child interiors, and presentation-copy state in a single 1,800-line
  module. These machines have similar listener and teardown patterns,
  but no shared small abstraction owns the invariant. Future P6 changes
  such as output-layout retirement and per-output cursor removal are
  likely to add another copy of the same lifecycle logic.
- **Evidence:** `src/backend/scene_node.c` is 1,790 lines and contains
  separate `tp_surf_track`, `tp_surface_watch`, `tp_surface_bind`,
  `tp_surface_output_track`, and presentation-copy structures. Each
  performs manual listener removal and member clearing. The module is
  already carrying 16-item fixed output tracking, as described in
  finding 1, rather than a reusable growable membership primitive.
- **Fix:** Split the protocol-facing surface/output membership machinery
  into a small internal module with explicit registration, snapshot,
  scale/enter/leave, and teardown operations. Keep scene geometry and
  node rendering in `scene_node.c`; unit-test the membership module
  independently, including suspension and output destroy.
- **Status:** partly addressed in 4f94c6f (0.7.47, R3 E4/R1):
  membership is smaller and linear, but still in `scene_node.c`.

### 3. The test target mixes normal checks with hardware assumptions
  in an opaque all-in-one target (low)

- **Where:** `Makefile:600-643`, `tests/smoke-headless.sh`,
  `tests/run-input-headless.sh`, `tests/run-visuals-gles2.sh`
- **What:** `make test` is the only broad acceptance command and executes
  unit binaries, nested/headless Wayland processes, pointer suites at
  multiple scales, symbol retirement scans, and GLES2 pixel proofs in one
  target. This makes a focused module failure difficult to isolate and
  makes local resourcing or environment-specific output behavior less
  visible. The suite also performs no explicit ASan/UBSan pass in the
  normal target, even though multiple review records refer to sanitizer
  verification.
- **Evidence:** Running `make test` passed and exercised the retirement
  checks and headless paths, but its output is one combined sequence
  with no separate per-area acceptance target. The repository has
  sanitizer-built test support only in specific historical review
  records, not a discoverable normal Make target.
- **Fix:** Preserve `make test` as the release gate, but add named test
  groups such as `test-unit`, `test-headless`, `test-input`, and
  `test-retirement`, and expose an ASan/UBSan configuration for focused
  reruns. Do not require privileged or live hardware tests in the normal
  unit subset.
- **Status:** fixed in 8fd9ec9 (0.7.47, R3 R3): `test-unit`,
  `test-retirement`, `test-headless`, `test-input` and `SANITIZE=1`.

## Limits

This review did not run a live DRM, hotplug, VT-switch, or GPU-reset
session and did not exercise more than 16 outputs or more than 32 pointer
devices. It did not review vendored Lua internals or upstream wlroots
code. Static findings are exact code observations; only `make test` was
run for runtime evidence.
