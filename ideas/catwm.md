# catwm

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic tiling ("Cute And Tiny Window Manager").
- **Language / config / size:** C; compile-time `config.h`.
- **License & status:** MIT License; dormant (CSV notes v0.3, 2019).
- **Foundation / base:** Minimal Xlib window manager; ancestor of `dminiwm`, `monsterwm`, `FrankenWM`, and `sara`.
- **Repository:** <https://github.com/pyknite/catwm>
- **Scope:** Bare-bones single-purpose tiling WM meant to be read in one sitting and hacked directly.

## Ideas worth taking

- **Readable, hackable baseline.** `adopt` in spirit (matches `tam-pane 0.8.42`'s small C17 modules and plain Make). A clean core that explains itself invites careful contributors and easier bug audits.
- **Proof-of-lineage minimalism.** Studying how `catwm` branched into `dminiwm`, `monsterwm`, `FrankenWM`, and `sara` highlights the exact recurring pressures (async protocol, floating support, gaps, runtime config, external hotkeys).

## Things to avoid

- **Fork-per-user `config.h` model.** Every feature or binding becomes a maintained C patch; `tam-pane` solves this once with sandboxed Lua 5.5 and `tam-pane msg`.
- **Single-file monolith past toy scale.** Once Wayland protocols, input, multi-monitor, and idle policy enter the picture, `tam-pane`'s small-module split beats a single C file.
- **Xlib synchronous core.** Not applicable to `tam-pane`.

## Where to look

- <https://github.com/pyknite/catwm>
