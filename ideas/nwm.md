# nwm

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic tiling with vertical stacking, horizontal tiling, grid, and fullscreen layouts.
- **Language / config / size:** JavaScript (Node.js 0.12/4.0 era) with a C/C++ native X11 binding (`libx11` + `libxinerama`).
- **License & status:** MIT License; dormant (Node 0.12/4.0 era).
- **Foundation / base:** Thin native C/C++ binding emitting X11 events to Node.js; user config via `package.json` / `nwm-user`.
- **Repository:** <https://github.com/mixu/nwm>
- **Scope:** Programmable WM where layout functions and rules are written in JavaScript.

## Ideas worth taking

- **Clean event bridge from C core to sandboxed scripting.** `adopt` (matches `tam-pane 0.8.42`'s C17 core + sandboxed Lua 5.5 split). Pushing normalized window events across a narrow boundary keeps policy customizable while leaving rendering, input, and protocol safety in C.
- **Per-workspace layout switching.** `adopt` (already supported via `tam-pane`'s 9 tags and 4 layouts).

## Things to avoid

- **Node.js / V8 runtime as WM host.** Massive memory footprint, GC jitter, and fragile native-addon churn across Node major versions (demonstrated by being stuck in Node 0.12/4.0). Lua 5.5 is orders of magnitude smaller and cleaner.
- **npm/`package.json` config ecosystem.** Pulling an entire JS package manager to configure a window manager creates supply-chain and bitrot hazards.
- **Arbitrary layout code in user config running unsandboxed.** `tam-pane` keeps Lua 5.5 sandboxed and layout math deterministic in C17.

## Where to look

- <https://github.com/mixu/nwm>
