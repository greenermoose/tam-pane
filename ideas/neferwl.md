# NeferWL

*Notes from source: https://github.com/bnema/neferwl, read at commit `d0be002` (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; dynamic column-based tiling with `cascade`, `scroll`, and `fixed` overflow modes, tabbed groups, floating windows, live workspace overview, and a stash.
- **Language, config & size:** Go 1.27 with `CGO_ENABLED=0` (no cgo; loads libwayland, Vulkan, libinput, and GBM via `purego`); key=value text config (`$XDG_CONFIG_HOME/neferwl/config`); about 120,300 non-test Go lines (310,600 lines including tests).
- **License & status:** AGPL v3.0 (`LICENSE`); active, early alpha.
- **Foundation / base:** own compositor with Vulkan renderer, DRM/KMS direct scanout, explicit sync, VRR/HDR, PipeWire portal screencast, and Xwayland support.
- **Repository:** `https://github.com/bnema/neferwl`
- **Scope:** zero-cgo Go tiling compositor focused on strict package boundaries, low latency, energy-conscious visibility pacing, and explicit capture security.

## Ideas worth taking

- **Explicit three-state window render demand (`RenderDemand`).** `adopt` *(natural fit for `tam-pane`'s energy-first design)*.
  - Core assigns every window `RenderSuspended` (neither displayed nor captured; frame callbacks capped at 1 FPS), `RenderCaptureOnly` (off-screen but captured; keeps output cadence), or `RenderDisplayed` (visible on a powered output). Locking or powering off an output suspends even captured windows.
  - Source: `internal/domain/render_demand.go`, `docs/performance.md`.
- **Direct scanout with VRR flip gap and cursor piggybacking.** `consider` *(evaluate when `tam-pane` adds VRR or direct scanout)*.
  - Fullscreen eligible buffers bypass composition; under VRR, cursor moves ride on the game's next frame instead of forcing extra refreshes, and a short `render.vrr-flip-gap` (default 1 ms) prevents amdgpu panels from dropping to their minimum refresh rate.
  - Source: `docs/dev/architecture.md`, `docs/performance.md`.
- **Capture executable allowlist + unhideable red indicator.** `consider` *(valuable for `tam-pane` screencopy/capture security)*.
  - Checks real `/proc/<pid>/exe` device and inode against root-owned `/etc/neferwl/capture-allow` (refusing symlinks, group/other-writable files, or private bind mounts), and draws a 2-pixel red border (or corner square for window capture) excluded from the captured image.
  - Source: `docs/capture.md`.
- **Small, orthogonal layout traits interface.** `consider` *(aligns with `tam-pane`'s pure layout modules)*.
  - Splits layout capabilities into tiny groups (`Traits`, `Shape`, `Geometry`, `LaneSet`, `Navigator`, `Placer`, `Sizer`, `Overview`, optional `State`) with neutral defaults. Generic code queries one capability (`Bands`, `Spiral`, `PinsFullscreen`) instead of inferring from layout names.
  - Source: `internal/core/layout/layout_iface.go`, `docs/dev/layouts.md`.
- **Per-output content routing with lazy withdrawal.** `consider` *(reduces multi-monitor wakeups and buffer copies)*.
  - Outputs only receive surface contents for scenes they display, gated by route generation so a moved window is never drawn without pixels, while withdrawn surfaces drop lazily on their next commit.
  - Source: `docs/dev/architecture.md`.
- **Zero-allocation hot-path checks and strict dependency boundaries.** `consider` *(good engineering discipline to mirror in Make checks)*.
  - Uses pure domain/core packages, allocation-guard tests on hot paths, and explicit ownership of state without mutexes.
  - Source: `docs/dev/architecture.md`, `internal/app/wiring.go`.
- **Vulkan-only renderer with purego bindings.** `reject` *(in `tam-pane`, Mesa EGL/GLES2/GBM on `libtam` already meets our C17 footprint)*.
  - Vulkan + HDR10 + multi-GPU blit paths add substantial complexity and runtime size (56 MB RSS / 36 MB VRAM idle headless per `docs/performance.md`).

## Things to avoid

- **Go runtime and multi-goroutine channel plumbing.** 42 goroutines and typed channel wiring (`internal/app/wiring.go`) work well in Go, but `tam-pane` is a single-threaded, zero-global-state C17 server with minimal resident memory and no GC soft limits (`GOMEMLIMIT`).
- **Large codebase for early alpha.** ~120,300 non-test Go lines (~311k with tests) and custom `purego-*` bindings (`go.mod`) carry high maintenance weight compared to `tam-pane`'s small single-purpose C modules (<= ~800 lines).
- **Xwayland and embedded portal D-Bus serving inside the compositor.** `tam-pane` deliberately omits XWayland and keeps shell/UI concerns outside the compositor core.
- **AGPL v3.0 license.** Do not copy code directly without checking license compatibility and recording it in `UPSTREAM.md`/`COPYRIGHT`.

## Where to look

- `internal/domain/render_demand.go` (`RenderSuspended` / `RenderCaptureOnly` / `RenderDisplayed`)
- `internal/core/layout/layout_iface.go` and `docs/dev/layouts.md` (orthogonal layout traits)
- `docs/dev/architecture.md` (content routing, direct scanout, cursor images, zero-copy output)
- `docs/performance.md` (1 FPS hidden pacing, VRR flip gap, idle memory breakdown)
- `docs/capture.md` (inode-verified capture allowlist and indicator)
- `internal/app/wiring.go` (single-owner channel topology)
