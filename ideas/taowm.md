# taowm

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; manual frame-based tiling ("The Acutely Opinionated Window Manager"), starting each screen with **two side-by-side frames** tailored mainly for a browser and a terminal.
- **Language / config / size:** Go; compile-time `config.go`.
- **License & status:** BSD 3-Clause License; dormant (CSV notes 2013, though repo remains public).
- **Foundation / base:** Go X binding (`nigeltao/taowm`).
- **Repository:** <https://github.com/nigeltao/taowm>
- **Scope:** Ultra-opinionated, low-distraction keyboard WM using **Caps Lock** as a dedicated hyper/prefix modifier (including remapping `H/J/K/L` arrows, `Y/U/B/N` nav, copy/paste, tab cycling, zoom, and frame moves).

## Ideas worth taking

- **Caps Lock as a dedicated compositor modifier / chord layer.** `consider`. Repurposing an underused home-row key (`Caps Lock`) as a low-strain chord/modifier trigger eliminates awkward `Super`/`Alt` stretches and pairs naturally with `tam-pane 0.8.42`'s chord composer (offered as an option, not forced).
- **Minimal two-pane default mental model.** `consider` as onboarding inspiration: most real coding sessions live in 1–2 primary windows (editor/terminal + browser). `tam-pane`'s `master` and `scroller` layouts already make two-column focus effortless.
- **Unified window-list quick-jump (`Caps Lock + A` / number jump).** `consider` via `tam-pane msg` + launcher/dock integration. Direct jump-by-number reduces cycling fatigue across busy tags.

## Things to avoid

- **Hardcoding assumptions for exactly two apps.** Too rigid for general workstation use; `tam-pane` handles arbitrary apps across 9 tags and 4 layouts.
- **Mandatory global key remapping (e.g., hijacking copy/paste/tab keys everywhere).** Fragile across different apps and surprising for users with standard muscle memory; keep remaps opt-in in Lua 5.5 / chord composer.
- **Compile-time `config.go` and Go runtime.** `tam-pane` uses C17 + plain Make with runtime sandboxed Lua 5.5.

## Where to look

- <https://github.com/nigeltao/taowm>
