# FrankenWM

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic tiling with ~13 layout variants (v-stack, b-stack, grid, fibonacci/spiral, dualstack, equal, monocle) plus native floating.
- **Language / config / size:** Pure C; compile-time `config.h`.
- **License & status:** MIT / X Consortium License; dormant (no releases since 2020 per CSV; ArchWiki lists Active).
- **Foundation / base:** Heavily rewritten fork of `cloudef/monsterwm-xcb` using asynchronous XCB.
- **Repository:** <https://github.com/sulami/FrankenWM>
- **Scope:** Minimalist keyboard-driven WM with no built-in bar, desktop-specific minimize/maximize stacks, gaps, dynamic borders, and regex spawn rules.

## Ideas worth taking

- **Borderless monocle by default.** `adopt` (verify against `tam-pane 0.8.42`'s `monocle` layout). Dropping window borders when a single window fills the output reclaims pixels and removes visual noise.
- **Per-desktop minimize/maximize client stack.** `consider`. Lightweight hidden-client cycling complements or informs scratchpad ergonomics.
- **Regex-based window spawning rules.** `consider` (via Lua 5.5 rules rather than compiled tables). Matching app-id/title declaratively at map time keeps policy centralized and predictable.
- **No built-in status bar.** `adopt` (already in `tam-pane 0.8.42` via separate `tam-dock`).

## Things to avoid

- **Layout explosion (~13 variants).** `tam-pane 0.8.42` deliberately caps layouts at 4 (`dwindle`/`master`/`scroller`/`monocle`) to keep code small and muscle memory tight.
- **Compile-time `config.h`.** Recompiling C for keybinding or rule tweaks violates `tam-pane`'s runtime sandboxed Lua 5.5 model.
- **XCB-specific async idioms.** Relevant only as a lesson in avoiding blocking IPC; not applicable to `tam-pane`'s Wayland/libtam architecture.

## Where to look

- <https://github.com/sulami/FrankenWM>
