# foxwhale

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, experimental tiling compositor (batch notes classify as tiling; search results emphasize wire-protocol and rendering foundations rather than mature tiling layouts).
- **Language, config & size:** Zig. Exact line count not confirmed via web search.
- **License & status:** MIT License; experimental (exact maintenance cadence not confirmed via web search).
- **Foundation/base:** **No `wlroots`.** Implements its own Wayland wire protocol directly in Zig (`sendMsg`/`recvMsg` with ancillary FD passing, header parsing, object ID hash maps, XML protocol codegen), with `GLFW` and `Headless` backends and custom GLSL shaders. *(Note: the batch CSV listed `wlroots (uncertain)` — web search of `TOUR.md` confirms it does NOT use `wlroots`.)*
- **Repository:** `https://github.com/malcolmstill/foxwhale`
- **Scope:** From-scratch Wayland compositor exploring clean protocol/object abstractions, a headless backend, and a custom inspection/debugging protocol (`fw_control.xml` + `foxwhalectl`).

## Ideas worth taking

- **First-class headless backend.** `adopt` *(aligned with `tam-pane`'s headless/sandboxed Wayland testing workflows)*.
  - Separating the protocol core from display backends so tests can run headlessly catches surface/lifecycle bugs without hardware DRM/KMS.
- **Dedicated control/inspection protocol (`fw_control.xml` + `foxwhalectl`).** `consider` *(compare with `tam-pane msg` Unix-socket IPC)*.
  - Explicit runtime state inspection makes debugging custom Wayland server object tables much easier than reading raw debug logs.
- **Clean split between wire I/O, object tracking, and protocol handlers (`src/wl/` vs `src/implementations/`).** `adopt` *(matches `tam-pane`'s small single-purpose module rule on `libtam`)*.
  - Isolating socket framing and ancillary FD lifecycle from `wl_surface` / `xdg_surface` semantics keeps wire bugs from leaking into window management.

## Things to avoid

- **Reinventing a mature protocol stack in a second language (Zig).** `tam-pane` already implements its own Wayland server in C17 on `libtam` with Mesa (EGL/GLES2/GBM) and direct `libinput`; tracking Zig churn adds cost with no benefit here.
- **GLFW backend for production.** Useful for quick nested experiments, not a substitute for direct DRM/KMS + GBM + `libinput` with proper DPMS blanking/wake and energy-first idle handling.

## Where to look

- `https://github.com/malcolmstill/foxwhale` (`TOUR.md`, `src/wl/`, `src/implementations/`, `src/backend/`, `src/shaders/`, `fw_control.xml`)
