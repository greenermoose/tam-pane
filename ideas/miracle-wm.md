# miracle-wm

*Notes from source: https://github.com/miracle-wm-org/miracle-wm, read at commit `4dfeaa9` (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; manual/hybrid tiling (i3/Sway-style containers) with floating windows, animations, and a carousel overview.
- **Language, config & size:** C++23 with CMake; YAML hot-reload config; about 42,500 lines in `src/`, plus 8,400 lines in `miracle-wm-c/` (C plugin ABI) and 4,900 lines in `miracle-plugin-rs/`.
- **License & status:** GPL v3 (`LICENSE`); active (project version `0.12.0` in `CMakeLists.txt`).
- **Foundation / base:** Mir (`miral` / `mir::geometry`), WasmEdge (optional `libmiracle-wm-plugins.so`), `nlohmann/json` for i3/Sway-compatible IPC, and optional GTK clients for the error reporter and debug overlay.
- **Repository:** `https://github.com/miracle-wm-org/miracle-wm`
- **Scope:** i3/Sway-like keyboard-driven tiling on Mir with animations, WebAssembly plugins, accessibility helpers, and multi-monitor workspaces.

## Ideas worth taking

- **Pure, two-pass carousel/overview layout.** `consider` *(if `tam-pane` adds an overview after 0.8.42)*.
  - `carousel_layout::compute` computes uniform aspect-preserving scales in pass 1 from window sizes and distance falloff, then chains slots edge-to-edge in pass 2 with fractional anchor interpolation so the strip slides continuously without dead air.
  - Pure geometry helper with no compositor state — matches `tam-pane`'s pure layout rule.
  - Source: `src/carousel_layout.cpp`.
- **External error-reporter client fed by IPC events.** `adopt` *(fits `tam-pane` 0.8.42's split with `tam-dock` and Unix-socket IPC)*.
  - Instead of embedding a UI toolkit inside the compositor, `ErrorReporterController::on_config_changed` spawns a separate client only when config errors exist and pushes updates over IPC while it is running (checked via `kill(pid, 0)`).
  - Source: `src/error_reporter_controller.cpp`.
- **Proportional split insertion with remainder assigned to the last container.** `consider` *(compare against `tam-pane`'s `src/layout/dwindle.c`)*.
  - `insert_node<IsVertical>` shrinks existing siblings proportionally to `requested_item_size` (`floor(total / (n + 1))`) and gives rounding leftovers to the final item so total span stays exact.
  - Source: `src/tiling_algorithms.h`.
- **Dedicated dying-surface manager for close animations.** `consider` *(only behind `tam-pane`'s narrow effects interface)*.
  - Separates closing-window visuals from container ownership when a container is removed, keeping teardown clean.
  - Source: `src/dying_surface_manager.h`.
- **i3/Sway-compatible IPC binary framing.** `reject` *(in `tam-pane`, line-based Unix-socket IPC `tam-pane msg` shipped in 0.2.3)*.
  - `ipc_connection_manager.cpp` implements the `i3-ipc` magic header with `nlohmann/json` payloads; `tam-pane` avoids JSON libraries and matches its own shell (`tam-dock`).
  - Source: `src/ipc_connection_manager.cpp`, `src/ipc_command.h`.
- **WebAssembly plugin system (WasmEdge).** `reject` *(conflicts with `tam-pane`'s lightweight C17 + embedded Lua 5.5 design)*.
  - Isolates WasmEdge (and its bundled LLVM) in `libmiracle-wm-plugins.so` loaded with `RTLD_LOCAL` (`plugin_manager_impl.h`) and exposes host callbacks over linear memory (`plugin_manager_impl.cpp`, 2,486 lines). Smart isolation for a Wasm host, but vastly heavier than `tam-pane`'s budgeted Lua 5.5.
  - Source: `src/plugin_manager_impl.h`, `src/plugin_manager_impl.cpp`, `miracle-plugin-rs/README.md`.

## Things to avoid

- **Heavy plugin runtime and C ABI surface.** `src/plugin_manager_impl.cpp` is 2,486 lines, `miracle-wm-c/` adds ~8,400 lines, and WasmEdge brings bundled LLVM. `tam-pane` already extends safely via in-process Lua 5.5 with instruction budget, wall-clock deadline, and memory cap.
- **C++23 + Mir + CMake + GTK stack.** Pulls in a large object-oriented framework (`miral`), `nlohmann/json`, and optional GTK helper builds (`BUILD_ERROR_REPORTER`, `BUILD_DEBUG_OVERLAY` in `CMakeLists.txt`). `tam-pane` stays C17 with plain Make, `libtam`, Mesa, and direct `libinput`.
- **Global-style `shared_ptr` service graphs.** Classes like `DyingSurfaceManager` hold seven `std::shared_ptr` references to core subsystems; `tam-pane` keeps zero global state and small single-purpose modules (<= ~800 lines).

## Where to look

- `src/carousel_layout.cpp` (pure two-pass carousel math)
- `src/tiling_algorithms.h` (proportional `insert_node` helper)
- `src/error_reporter_controller.cpp` (external IPC-driven config error reporter)
- `src/dying_surface_manager.h` (decoupled close-animation lifecycle)
- `src/plugin_manager_impl.h` and `src/plugin_manager_impl.cpp` (WasmEdge host isolation)
- `src/ipc_connection_manager.cpp` and `src/ipc_command.h` (`i3-ipc` parser and socket)
