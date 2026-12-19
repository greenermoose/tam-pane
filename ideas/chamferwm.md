# chamferwm

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic tiling WM with built-in Vulkan compositor and custom shader borders/decorations.
- **Language / config / size:** C++; Python configuration and event callbacks.
- **License & status:** BSD 3-Clause License; dormant (CSV).
- **Foundation / base:** XCB + Vulkan renderer; can also run standalone as a Vulkan compositor for another X11 WM.
- **Repository:** <https://github.com/jaelpark/chamferwm>
- **Scope:** Programmable GPU-composited X11 tiler supporting user-supplied per-client decoration shaders and Python hooks.

## Ideas worth taking

- **Programmable border/decoration styling (within strict limits).** `reject` arbitrary user shaders inside the compositor by default; `consider` only minimal, declarative color/corner parameters via Mesa so energy-first idle and GPU simplicity stay intact.
- **Event callbacks for client and container lifecycle.** `adopt` (fits `tam-pane 0.8.42`'s sandboxed Lua 5.5 model and IPC events). Exposing clean map/focus/tag events enables automation without patching C.
- **Compositor decoupled from WM logic.** `consider` as architectural lens only — `tam-pane` deliberately integrates both cleanly via `libtam` + Mesa, avoiding X11's split-process tearing/sync hazards.

## Things to avoid

- **Heavy Vulkan pipeline + arbitrary user shaders.** Adds complexity, shader compilation stalls, and battery cost compared with `tam-pane`'s lean Mesa backend and energy-first idle goal.
- **Embedding Python as the config runtime.** Much heavier memory/startup footprint and weaker sandboxing than `tam-pane`'s sandboxed Lua 5.5.
- **C++ runtime/toolchain.** `tam-pane` is strictly C17 with plain Make.

## Where to look

- <https://github.com/jaelpark/chamferwm>
