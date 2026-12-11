# Native Wayland surfaces and buffers

0.8.3 adds the buffer and surface protocols to the native display on
libtam-wire. The host enables the protocol group before accepting clients.
It supplies surface lifecycle callbacks and receives a committed view with
geometry, buffer, input and opaque regions, and damage in both Wayland
coordinate spaces. The compositor cutover will connect this view to the
existing scene and renderer in 0.8.14. [Native regions](region.md) have
provided the algebra since 0.8.13.

## Commit ownership

A surface stores its pending and current state inline. Dirty bits cover
buffer attachment and the two persistent regions. An ordinary leaf commit
moves its modified regions and buffer reference and needs no commit record,
signal emission, or extension-state lookup. Region requests snapshot their
arguments. Frame callbacks accumulate until the host signals that the surface
can draw again. Surface and buffer damage remain in their original coordinate
spaces so the scene can transform and clip them where it accounts for output
damage.

Synchronized content updates wait in per-surface queues. A queued parent
records the latest unclaimed update for each child and snapshots child
positions and stacking. An immediately applied parent can read its pending
child list directly. Its transaction finishes before observers see any of the
updated surfaces. The compositor sees one notification per affected surface
and accumulated damage when the transaction applies several cached updates.
Desynchronizing a subtree applies updates as they become independent.
Dependency links clear from both ends during teardown. This keeps an
already committed parent from consuming a later child update. Client-local
limits bound live surfaces and deferred commits.

## Buffer storage and release

An attachment retains storage before commit. Only committing it creates a
compositor use. Replacing an attachment before commit therefore sends no
release. The current surface and any in-flight draw or scanout each hold a
use, and the transition to zero uses sends release while the client resource
is live. Destroying the protocol object removes its event target. Buffers
retain the pool or plane descriptors until the last storage reference drops.

An upload visitor can consume the current SHM attachment and end its
compositor use early. The surface retains the attachment's metadata for
later commits without an attach, and the renderer keeps its own uploaded
image. See [the cutover design](native-cutover.md).

Each shrink-sealed SHM pool uses one shared read-only mapping. Resize replaces
the mapping after validating the new extent. The host sees a borrowed pixel
pointer only during the read callback. For unsealed files, that callback uses
a checked, temporary read of one validated buffer extent. A file that is
truncated after validation can fail the read without faulting the
compositor. This fallback incurs a pixel copy when the host reads the
buffer. Attaching, committing and releasing SHM require no pixel copy.

The DMA-BUF global requires device, format/modifier and import capabilities
from its host. Plane descriptors transfer from one-shot parameters to the
buffer once validation and import checking succeed. DMA-BUF feedback uses
one sealed format-table fd shared across default and per-surface feedback.
Both currently describe the renderer's sampling capabilities. Output-specific
scanout tranches belong with the output and renderer integration.

## Presentation and references

Frame callbacks and presentation feedback use separate lifetimes. The host
takes feedback when sampling a commit, then resolves that sample once from
the matching output presentation or discard. Superseded unsampled feedback
is discarded, and disconnect unlinks the client's feedback resources.
Presentation uses the monotonic clock and the host supplies the output
timestamp, refresh interval, sequence, flags, and native output handle.
The display resolves the presenting client’s output bindings.

The pinned XML specifies the wire contract. wlroots at `42c5c04d`
provided reference behavior for resource lifetimes, synchronized child
updates, SHM, DMA-BUF validation, viewport bounds, and presentation. See
[UPSTREAM.md](../UPSTREAM.md) for the files consulted. The native path
advertises compositor v6, SHM v2, DMA-BUF v5, presentation v2, and v1 of
subcompositor, viewporter, and fractional scale. These are the implemented
handler versions.

The private-socket interop tests exercise the native path with
libwayland-client. `make bench-wire-surface` compares it with wlroots under
the same SHM protocol workloads. Desktop frame performance will be measured
following the cutover.
