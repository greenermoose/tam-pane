# R5 — Compositor ownership and performance before 0.8.29

- **Date** 2026-12-12
- **Reviewer** Codex 0.177.3, gpt-6.3-astra; dispositions completed by
  Claude Code 2.1.346, claude-opus-5-5, at 0.8.29
- **Revision** 2d8b9b607929915b6fa87e73e225185f7ade5429 (0.8.28)
- **Scope** Repository-wide structural review and focused source tracing of
  output transactions, rendering, input, native wire state, and lifetimes.
  Line numbers below refer to the reviewed revision.

## Summary

The same codebase contains a native Wayland server and the old server's
object model. The production build still carries both. Converting the
remaining objects exposes contracts that need explicit owners, particularly
a surviving child's keyboard target, the scanout buffer lock, and the
output's applied gamma state.

## Coverage

The inventory covered all 767 tracked files. The structural pass counted
loops, allocations, external calls and test references across the 159 source
files and 101 include files. It checked the 27 XML protocols against the
table inventory, the Make targets against the 70 test files, and the
architecture, review, performance and bug indexes against their records.
Generated tables and vendored Lua were examined at their integration
boundaries. The playpen, tools and historical records were classified by
purpose and build participation.

- **Backend and scene.** Keep the small registry and fixed swapchain.
  The cost to address first is repeated traversal and storage allocation
  within a frame. Output changes are rare compared with surface commits.
- **Wire and input.** Keep the existing per-client resource map and
  per-seat key bitmaps. A group can count holders by evdev code without
  allocating a key record on each down transition. Physical transitions
  update the native keymap. Nested events carry authoritative masks.
- **Window management.** The monitor, client, focus, presentation, shell
  and layer paths all depend on explicit invalidation at role teardown.
  Keep independent ordering for stacking and keyboard focus.
- **Policy and utilities.** Layout, tags, bindings, chords, settings,
  Lua, IPC, spawn, security policy and the output client were included in
  the structural pass. The small linear collections have no demonstrated
  need for an additional index. Keep Lua's deadline and memory checks.
- **References.** The local wlroots 0.20.2 tag (d7835334) supplied the
  output-state, surface-opacity, pointer and keyboard-group comparisons.
  The current checkout (42c5c04d) supplied the output and scene reference.
  Preserve the independent protocol clients and Pixman tests after unlinking.

## Findings

### 1. A detached child can retain the destroyed keyboard owner (critical)

At `src/native_scene.c:472`, a child borrows its parent's keyboard owner.
Detaching parks the child at line 440. Destroying the parent at line 389
clears the scene focus pointers but leaves that borrowed pointer in the
child. The wire server frees the parent in `src/wire/surface.c:421–453`.
Deferred membership at line 1344 still reads the owner even for parked
children. Destroy a parent while retaining a child, then drain the loop
under ASan. Invalidate all matching owners before freeing a surface and
recompute ownership when a subtree is attached again.

**Status** Fixed in 0.8.29. Destroying a surface clears the keyboard owner of
every parked descendant that borrowed it. `tests/test_wire_scene.c`
destroys a parent while a child survives and drains the loop under ASan.

### 2. Rejected direct scanout loses a buffer lock (high)

In `src/backend/scene.c:787–806` both the failed test and failed commit
clear the buffer pointer manually. wlroots' `types/output/state.c:80–84`
takes a lock and the finish path releases it through that pointer. A
rejected scanout can therefore keep a client buffer busy after fallback.
Use the same owned-state cleanup on both failures. Force each failure
independently and check the final release count.

**Status** Fixed in 0.8.29. Both the failed test and the failed commit unlock the
buffer they set before clearing the state.

### 3. The opaque hint can remove pixels outside the window (high)

`src/wire/surface.c:177–192` preserves the client's opaque region.
`src/backend/scene.c:323–352` translates it and subtracts it from all
remaining output damage. A small ARGB window with a larger hint can
prevent a neighboring area from repainting. wlroots clips the hint in
`types/wlr_compositor.c:460`. Intersect each hint with the current logical
surface before translation, retaining the original for subsequent resizes.
Check background pixels outside the window at integral and fractional scale.

**Status** Fixed in 0.8.29. Each opaque rectangle is clipped to the current
logical surface before translation; the stored hint is unchanged.

### 4. Gamma restoration depends on an unrelated serial change (medium)

`src/gamma.c:138–190` clears the native client ramp and damages the
output. If the night-light serial stayed equal, no ramp is submitted.
`src/backend/kms_state.c:623–699` retains the previous blob. Conversely
the active client ramp is submitted again on every frame. Track a dirty
output ramp, including explicit reset, and acknowledge it on successful
commit. Test set, unchanged frame, clear and retry after a failed commit.

**Status** Fixed in 0.8.29. The monitor keeps a dirty flag for the output ramp.
A client ramp is pushed once and acknowledged on a successful commit;
clearing it marks the output dirty so the night-light or identity
table is restored. `test_native_output_control` sets, clears and
checks the ramp.

### 5. A failed entry allocation produces an incomplete frame (medium)

`src/backend/scene.c:257` returns from a single leaf visit on allocation
failure. Both direct scanout and painting can then treat the partial list
as complete. Propagate collection failure, discard partial results and
retain full damage for retry. Inject failure at the seventeenth visible
leaf, with an overlay above a fullscreen surface.

**Status** Fixed in 0.8.29. Collection reports failure, discards the partial
list and keeps full damage for the next frame.

### 6. Rectangle intersection overflows at opposite extremes (medium)

`include/tam-pane/geom.h:84–86` computes endpoints and the span of
disjoint inputs in signed 32-bit arithmetic. An isolated UBSan probe
reported signed overflow. At -O2, width-two rectangles starting at
INT32_MIN and INT32_MAX minus two yielded a spurious width-five hit.
Widen endpoints, reject disjoint inputs before narrowing and also widen
the closest-point calculation. The proposed patch passed 76 geometry
checks under UBSan.

**Status** Fixed in 0.8.29 as proposed. `tests/test_geom.c` covers the extreme
inputs.

### 7. Fragmented clipping spends time crossing empty bands (medium)

`src/region.c:160–207,275–309` runs the generic sweep even for a pure
intersection. The 32-box benchmark took approximately 474 ns against
249 ns for Pixman. A separate two-band sweep with cached span boundaries
and an inline append capacity check gave 160–170 ns across three runs,
with Pixman at 250–258 ns. Each run used 11 rounds of 150,000 operations.
The draft passed 2,000 bitmap comparisons and 300 additional randomized
fragmented comparisons including aliases and allocation failure.

**Status** Fixed in 0.8.29. The dedicated intersection sweep measured 160 ns
against Pixman's 250 ns ([PR21](../perf/PR21-native-compositor.md)).
`tests/test_region.c` adds the fragmented, aliased and allocation
failure comparisons.

### 8. Repeated whole-scene work obscures small updates (medium)

`src/native_scene.c:307–324,1860–1890` allocates an extra record per
feedback sample and walks all surfaces on a deferred sync. At line 1364
a feedback request can force damage for the full visible area. The SHM
path at `src/backend/scene_node.c:854–887` allocates and copies every row
on each attachment, even with a cached GPU texture. Measure a small update
in a large window under a mixed-output workload. Queue feedback directly,
limit ordinary synchronization to changed surfaces and only reuse SHM
storage with exclusive ownership. Keep full invalidation on layout changes.

**Status** Partly fixed in 0.8.29. Feedback samples link directly into the
output's list. SHM storage is reused when the scene holds the only
lock, and a single identity commit copies and uploads only its damaged
rows. Deferred synchronization still walks every surface; output
membership is recomputed only when `outputs_dirty` is set. A full
repaint of a large SHM window still costs about twice the CPU of
wlroots because it copies twice (PR21); open for 0.8.30.

### 9. Fixture code and production state share large translation units (low)

Eighteen source files exceed the project's approximate 800-line guideline.
`src/native_scene.c` and `src/backend/scene_node.c` each exceed 2,000 lines.
`tests/test_input_headless.c` spans 11,261 lines. Separate production
objects from fixture adapters, and group scene code by resource lifetime,
frame presentation, capture and focus. Keep executable protocol names
independent of library names when checking retirement. The performance
index also omits PR06, PR07, and PR18 through PR20.

**Status** Partly addressed in 0.8.29. Capture moved to `src/native_capture.c`
and shared scene types to `src/native_scene_internal.h`. The platform
types are in their own files ([platform.md](../arch/platform.md)).
`src/native_scene.c` (1,868 lines), `src/backend/scene_node.c` (2,136)
and `tests/test_input_headless.c` remain above the guideline. The
performance index now lists PR18 to PR21.

### 10. The gamma check raced its reader thread (low)

Found while finishing 0.8.29. `test_native_output_control` checked the
applied ramp after a fixed number of roundtrips, but a worker thread
reads the table. Under ASan the worker was slower and the check failed.
The protocol has no success event, so the test now blocks on the
compositor loop, which the worker wakes through its eventfd, until the
ramp lands or the client sees `failed`.

**Status** Fixed in 0.8.29.

### 11. A false dangling-pointer warning in signal emission (low)

GCC 15 warns that `tp_signal_emit_mutable` stores stack markers in the
listener list. Both markers are unlinked before the function returns,
as in libwayland's `wl_signal_emit_mutable`. The warning is silenced in
that file with a comment explaining why.

**Status** Fixed in 0.8.29.

## Limits

The structural inventory does not establish exhaustive branch coverage.
The detailed paths above were traced in the pinned sources. Only geometry,
region and the draft input primitives received isolated execution in this
review. Real display timings, VT and suspend behavior, and hardware plane
acceptance require the integrated build. No compositor session was changed.

After the fixes, `make test` and `make SANITIZE=1 test` pass on the
0.8.29 tree with libtam 0.29.1. Hardware acceptance remains with Fred.
