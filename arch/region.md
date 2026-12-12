# Native region algebra

Since 0.8.13, tam-pane owns the regions used for native Wayland surface
state, scene damage and occlusion, software cursor clips, and EGL
rendering. A region consists of half-open boxes in the caller's coordinate
space. Rectangle constructors calculate endpoints in 64 bits and clamp
them to the signed 32-bit range. Empty rectangles contribute no area.

## Storage and operations

The region keeps its bounds inline. Empty regions and regions with one
box need no heap allocation. Larger regions store horizontally sorted
spans in vertically ordered bands. Touching spans merge, and adjacent
bands with matching spans share one set of boxes. This gives readers a
canonical rectangle stream and lets point queries use binary search.

Common cases use bounds checks and box arithmetic. Union and
subtraction sweep the bands of both operands and use span endpoints to
track coverage. Since 0.8.29 intersection has its own sweep: it emits
output only where both operands have a band, skips bands of one operand
that lie entirely in a gap of the other, and keeps the current band's
span range when only the other operand advances. Each output band is
merged with the previous one when their spans match. This took the
32-box fragmented clip from about 474 ns to 160 ns, below Pixman's
250 ns ([PR21](../perf/PR21-native-compositor.md)).
The sweep uses stack scratch for up to 32 boxes and grows it as needed.
An operation can alias either operand and preserves its destination if
allocation fails. Copy keeps the source, move transfers storage, and
rectangle enumeration borrows storage until the next mutation.

## Lifetimes and failure handling

Wayland region requests keep input and opacity snapshots independent of
later edits to the region resource. Deferred surface commits transfer
ownership of the region buffers. The default input region remains
distinct from an explicitly empty region. The two damage coordinate
spaces stay separate until the host applies them. Wire allocation errors
use the Wayland no-memory path.

Scene damage falls back to a whole-output redraw if damage accumulation
or clipping in the age ring fails. Failed optional occlusion subtraction
leaves the previous damage in place, so extra pixels may be repainted.
A failure to build required draw clips skips the output commit and
schedules a new frame with full damage. EGL clips individual boxes
against the draw or upload bounds without allocating a temporary region.

## Compatibility and measurement

The wlroots reference at `42c5c04d` covers `types/wlr_region.c`,
`types/wlr_compositor.c`, `types/wlr_damage_ring.c`,
`types/scene/wlr_scene.c`, `types/output/state.c`, and `util/region.c`.
These were consulted for state ownership, damage, and clip semantics.
Since 0.8.29 the compositor does not link Pixman. `tests/test_region.c`
compares every operation against Pixman on random and fragmented
inputs, including aliased operands and injected allocation failure.

`make bench-region` compares the native operations with the Pixman
operations used by wlroots. All three measured workloads are now faster
than Pixman. See [PR14](../perf/PR14-region.md) and
[PR21](../perf/PR21-native-compositor.md).
