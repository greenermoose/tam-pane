# Denial

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, hybrid (stacking/tiling/scrolling — per CSV metadata; search confirms layouts, panels, overview, and lock screen rendered by the embedded shell, including desktop and touch-first mobile shells).
- **Language, config & size:** Rust (core compositor) + Dart/Flutter (embedded UI shell). Exact line count not confirmed via web search.
- **License & status:** GPL-3.0-or-later; alpha-stage, active.
- **Foundation/base:** Smithay (Rust) + embedded Flutter Engine via the Flutter Embedder API (imports Wayland client DMA-BUFs directly as GPU textures via `EGL_EXT_image_dma_buf_import`, renders into GBM buffers for KMS presentation).
- **Repository:** `https://github.com/denialwm/denial`
- **Scope:** Experimental desktop/mobile Wayland compositor embedding the Flutter engine in-process for shell UI, layouts, animations, overview, and lock screen.

## Ideas worth taking

- **Zero-copy DMA-BUF texture import into the compositor scene.** `adopt` *(aligned with `tam-pane`'s Mesa EGL/GLES2/GBM stack on `libtam`)*.
  - Importing client DMA-BUFs directly without CPU readbacks or intermediate pixel copies keeps frame presentation energy-efficient and fast.
- **Live shell/UI reload without restarting the compositor.** `adopt` *(conceptually already in `tam-pane` via Lua 5.5 live reload and separate `tam-dock` process)*.
  - Iterating on UI/layout without killing client sessions matters heavily for daily usability.

## Things to avoid

- **Embedding a full UI engine (Flutter/Dart) inside the compositor process.** This runs directly against `tam-pane`'s separation of compositor and `tam-dock` shell, C17/plain-Make simplicity, memory/energy footprint, and small module boundary. A bug or frame spike in a giant UI runtime would stall or crash the entire display server.
- **Continuous UI-framework animation overhead.** `tam-pane` is energy-first: an idle desktop draws no frames, and visual effects stay behind a narrow interface.
- **Large Rust/Smithay + Dart toolchain.** `tam-pane` builds cleanly with plain Make and C17 on `libtam`, with no external compositor framework.

## Where to look

- `https://github.com/denialwm/denial` (README and architecture documentation)
- Phoronix coverage of Denial's Smithay + Flutter Embedder DMA-BUF pipeline
