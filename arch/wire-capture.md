# Native capture

Tam-pane 0.8.11 implements wlr-screencopy v3, ext-image-copy-capture
v1, and the output and foreign-toplevel image-source factories. The
native display checks the capture role for all four globals. Protocol
requests live in `wire/capture_protocol.c` and jobs in `wire/capture.c`.

The pinned protocol XML defines the wire behavior. The reference was
wlroots at `42c5c04d`, especially its output-commit handling, swapchain
constraints, cursor sources, and resource lifetimes. Tam-pane shares
the sample across clients and can limit SHM writes to the damaged
part of the destination.

## Host and scheduling

The host enables capture after the desktop and lock protocols. It
publishes buffer-pixel dimensions, transform, and whether each
source mode supports DMA-BUF targets. A window source belongs to a
mapped foreign toplevel. Its sample must come from that window's
surface tree. A capture of an occluded window therefore uses the
window tree outside the output render pass. Retire the source
automatically on unmap or output removal. The host withdraws modes
when their content becomes unavailable.

Content, content with a painted cursor, and the separate cursor image
have independent damage. The host publishes conservative damage in
buffer pixels, and submits a sample on the display thread. The first
capture schedules a sample, as does ordinary screencopy. Subsequent
damage-driven captures wait until relevant damage arrives. One
pending request per source mode coalesces waiting frames. A submitted
sample must match the configured size, carry a monotonic timestamp,
and remain valid throughout the call. A null sample fails the waiting
copies and allows a retry. Host callbacks defer dispatch and source
teardown until they return.

Screencopy crops in logical output coordinates, clipping before
scaling with outward-rounded edges and applying the inverse transform.
It copies the complete crop. Each ext session accumulates conservative
rectangular source damage. It reports that damage and writes the
union of source damage and the client's buffer damage. After a failed
asynchronous copy the next frame starts with full damage.

## Buffer ownership and completion

Output and window captures use XRGB8888. Separate cursor images use
ARGB8888. The server submits GPU copies before borrowing the source
mapping for SHM, since a texture import can itself need access to that
mapping. A SHM sample is mapped or read back once for the whole batch.
Shared pool storage uses a reusable writable mapping when
shrink-sealed. For unsealed pools, use positional writes through a
separate file description to avoid racing truncation in a mapping or
inheriting a client-controlled append flag.

The host supplies renderable DMA-BUF format and modifier pairs from
the same device as linux-dmabuf. The wire server checks those pairs
against its import table before advertising them. Ext sessions
advertise the device and modifiers. Screencopy v3 advertises the
FourCC and still validates the destination modifier at submission.

The EGL adapter copies into the destination framebuffer with
nearest sampling, blending disabled, and a damage clip. The sample
must be independent compositor-owned storage to prevent simultaneous
reads and writes to the same image. Mesa handles DMA-BUF implicit
synchronization. A native EGL fence keeps the source and destination
pinned until the copy completes. With no exportable fence, the
capture pass waits before restoring the render context. Events and
buffer reuse follow completion. A lock stops sessions immediately.
An already submitted frame remains pinned until its fence signals
and can then report failure, never ready.

## Verification boundary

The private Wayland fixture checks negotiation, exact SHM pixels,
region transforms, window target lifetimes, cursor metadata, and
delayed completion during a session lock. It submits synthetic
DMA-BUF descriptors through the normal protocol and uses a controlled
copy callback. `make test-capture-egl` verifies a real GBM import, fence completion,
and exact pixel results for a cropped GPU copy and partial update.
[PR12](../perf/PR12-wire-capture.md) measures read-safe delivery
against wlroots for both buffer transports.
