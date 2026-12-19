# Gamescope

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** Borderline — single-game Wayland micro-compositor (formerly `steamcompmgr`) designed for isolated game sessions, scaling, HDR, and SteamOS/Steam Deck.
- **Language, config & size:** C++ (plus C), built with Meson; substantial specialized codebase, exact LOC not verified.
- **License & status:** BSD-2-Clause (with minor BSD-3-Clause/MIT components); actively and heavily maintained by Valve.
- **Foundation/base:** Custom Wayland/XWayland micro-compositor stack (exact sub-dependencies not verified here).
- **Repository:** `https://github.com/ValveSoftware/gamescope`
- **Scope:** Single-game session compositor with virtual resolution scaling, post-processing, and HDR — not a multi-window tiling WM.

## Ideas worth taking

- **Direct scanout / low-overhead presentation for a single fullscreen client.** `consider` — directly relevant to `tam-pane 0.8.42`'s energy-first idle and low-latency goals when a single client fills an output (e.g., `monocle`/fullscreen).
- **Nested compositor mode for testing/development.** `consider` — a clean nested test path via `libtam` is valuable for iterating on `tam-pane` layouts without taking over the host VT.
- **Heavy gaming/HDR/upscaling/XWayland pipeline.** `reject` — outside `tam-pane`'s core scope; keep gaming micro-compositing separate rather than bloating the desktop compositor.

## Things to avoid

- **C++ + Meson build weight and game-specific shader/upscaler complexity.** Conflicts with `tam-pane`'s C17 + plain Make + small-module constraints.
- **XWayland-centric architecture.** `tam-pane 0.8.42` intentionally excludes XWayland.

## Where to look

- `https://github.com/ValveSoftware/gamescope` — README for presentation/direct-scanout and nested-session design concepts.
