# R6. C module boundaries and correctness

Reviewed 2026-12-29 by Codex 0.180.0, gpt-6.3-astra. Baseline
`4deded7`, refactoring and checks recorded in [W216](../work/W216-c-refactor). The inventory includes
production, tests and playpen. Generated tables were checked by protocol
parity and vendored Lua at its interface. GCC analysis covered the
handwritten production modules. Manual tracing focused on the affected
paths, including callbacks that can outlive a window or output.

## Size and organization

The tree went from 210 to 260 C files outside third_party, including
generated tables. Total C lines there went from 94,694 to 94,054.
The check covers 238 handwritten files. The longest is `src/monitor.c`
at 994 lines. The last column counts the file at the old path after
moving work into separately compiled modules.

| Original file | Before | After |
|---|---:|---:|
| tests/test_input_headless.c | 12021 | 350 |
| tests/test_input_headless_client.c | 2769 | 607 |
| src/native_scene.c | 2105 | 526 |
| tests/test_lua.c | 2088 | 415 |
| src/visuals.c | 1592 | 413 |
| src/ipc_proto.c | 1572 | 625 |
| src/backend/kms_state.c | 1492 | 664 |
| src/ipc.c | 1407 | 830 |
| src/backend/scene_node.c | 1377 | 641 |
| src/lua_bindings.c | 1312 | 600 |
| src/lua.c | 1303 | 894 |
| src/client.c | 1120 | 726 |
| src/wire/capture.c | 1114 | 603 |
| src/wire/seat.c | 1106 | 790 |
| src/backend/nested.c | 1045 | 873 |
| src/backend/scene.c | 1013 | 446 |

## Findings

1. **Monitor parsing, medium.** At baseline `src/lua.c:817` accepted
   string positions outside the table bounds. Mode and coordinate
   conversion also lacked overflow checks. [B63](../bugs/B63-monitor-coordinates.md)
   fixed in `dc2f429`. The Lua controls suite tests both forms.
2. **Nested startup, medium.** At `src/backend/nested.c:122` a positive
   overflow became LONG_MAX pending windows. [B64](../bugs/B64-nested-output-overflow.md)
   fixed in `dc2f429`. The environment test also preserves zero.
3. **Repeated traversal.** Indexed access on linked lists rescanned the
   same siblings during mirroring and effects. `3a558ea` uses a forward
   walk, shares checked array growth across both paint arrays and moves
   a trailing IPC fragment once per line batch. Tests exercise sibling
   and surface order and two requests in a single write.
4. **Output state.** A process-wide list keyed by monitor required a
   search even for cursor damage. `36eb445` stores a lazy pointer on the
   monitor and clears it on abandonment. The existing output layout
   membership check prevents recreation during removal. The headless
   lock and idle suite checks reuse.

## Other choices and analyzer results

A local optimized sweep queried membership once per inserted item in
the default dwindle layout, repeating about 100,000 lookups per size.
At 8, 32, 128 and 512 windows the sweep took approximately 0.08, 1.08,
14.44 and 305 microseconds respectively. A reverse index adds lifecycle
work per tag slot, including parked layouts. Retain the current search
for typical window counts. These figures measure membership alone.

Keep separate client, focus and stacking orders. Retain key bitmaps and
the event queue's bounded batches. Secondary copy matching still scans
a list per source. A per-presentation index would need invalidation at
source destruction. Evaluate that cost on large mirrored trees before
adding another source reference.

GCC reported 14 diagnostics across ten production files. The review
did not reproduce an additional failure from them.

- Launch teardown unlinks the list element before freeing it. The next
  iteration reads the new head. The median loop fills its sorted prefix
  and the recorder bounds the sample count. Color inputs have six or
  eight digits, so decoding writes at most four bytes.
- The session factory transfers ownership to the returned session.
  Wallpaper state belongs to the monitor. Gamma jobs free their table
  at cleanup and deliberately read one extra byte to detect file growth.
  Pool teardown closes the cached write descriptor. A temporary SHM
  snapshot is read in full before copying padded rows.
- Reapplying the same mode array leaves the inventory unchanged and
  skips the copy. Seat callers check for a surface before the focus
  predicate. Directional focus requires a live server at the binding
  call site. Passing a null server directly remains outside that contract.

## Verification and limits

The split alone preserved baseline check totals. Normal and ASan/UBSan
suites passed with the new regression checks. The optional compose
suite and the dock base smoke test passed with the normal build.
Protocol parity covered 90 interfaces and 472 messages. The output
client passed its headless check.

The [overview](../arch/overview.md) shows the resulting runtime paths.
Headless testing exercises simulated devices. Live KMS, physical hotplug,
VT changes and hardware capture remain outside this verification.

## Timing checks

Five alternating runs of the seat benchmark exposed a small cost in
the initial module split. Pointer lookup and event forwarding crossed
translation units for every batch. Moving those short helpers into the
private seat header reduced motion time from roughly 125 to 120 ns per
sample. Across the final five pairs the medians were 117.7 ns at baseline
and 120.2 ns after the split. Mixed motion, buttons and wheel events
measured 285.2 and 285.8 ns. Each sample series had 2,000 events.

The 300-frame headless presentation runs measured median frame intervals
of 15.89–15.91 ms at baseline and 15.86–16.34 ms after the monitor change
for shared memory. With a subsurface the ranges were 15.87–16.03 and
15.90–15.98 ms. Process CPU time varied by a few 10 ms clock ticks
between runs. These short tests show no consistent frame-time gain.
They do not measure physical scanout.
