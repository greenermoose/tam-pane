# scoot

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; scrolling columns (niri-inspired sideways-scrolling tiling).
- **Language / config / size:** Rust; TOML configuration. Exact LOC/size not confirmed from search results.
- **License & status:** MIT License. Active project (docs at `scoot.sh`).
- **Foundation / base:** Smithay fork; supports both a built-in CPU renderer (for headless/VM/container use) and GPU scanout.
- **Repository:** https://github.com/scoot-sh/scoot
- **Scope:** A scriptable, automation-friendly scrolling Wayland compositor with full IPC parity (`scoot msg`), `--headless` virtual framebuffer mode, and client-only remote control.

## Ideas worth taking

- **`wait-idle` pacing primitive in IPC.** `consider`
  - `scoot msg` offers a `wait-idle` command (default `--quiet-ms 200`) that blocks until nothing has redrawn for a quiet window. In `tam-pane`, an equivalent query/wait primitive in `tam-pane msg` would make automated tests and screenshot scripts deterministic without polling or arbitrary sleeps—and fits directly with `tam-pane`'s idle-draws-no-frames invariant.
- **Full parity between keybindings and IPC actions.** `adopt` (aligns with `tam-pane 0.8.42`'s `tam-pane msg`)
  - Every interactive action being reachable over IPC makes scripting, chord bindings, and tests share a single dispatch path.
- **Headless framebuffer mode for deterministic testing.** `consider`
  - Running the compositor headlessly for automated tests without requiring a physical display helps verify layout geometry, focus, popup grabs, and idle frame suppression.
- **IPC event subscription and coordinate/grab safety rules.** `consider`
  - Handling window-vs-keyboard focus, popup grabs, and physical-to-logical coordinate conversion explicitly at the IPC boundary prevents subtle automation bugs.

## Things to avoid

- **Building a full software CPU renderer into `tam-pane` just for containers.** `tam-pane` targets direct hardware via `libtam` + Mesa (EGL, GLES2, GBM) + `libinput`. Headless testing can rely on existing offscreen/GBM/Mesa paths rather than maintaining a second full pixel renderer.
- **TOML-only static config.** `tam-pane` uses sandboxed Lua 5.5 for expressive, safe, live-reloaded configuration.
- **Remote macOS client-only mode / agent-driving bloat.** Keep IPC lean and focused on local Unix-socket control (`tam-pane msg`).
- **Rust / Smithay fork stack.** Maintenance cost of carrying a forked compositor framework runs counter to `tam-pane`'s small C17 modules.

## Where to look

- https://github.com/scoot-sh/scoot
- https://scoot.sh (IPC, `scoot msg`, `wait-idle`, and CPU/GPU renderer docs)
