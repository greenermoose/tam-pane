# Yggdrasil

*Notes from source: https://lab.braxton.onl/braxton/yggdrasil, read at commit `d08ce67` (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, hybrid per-workspace tiling (`scrolling`, `dwindle`, `master`, `stacking`) with tab groups, scratchpads, and an overview.
- **Language, config & size:** C++23 with live-reloaded TOML (`tomlplusplus`); ~111,798 lines in `src/` (393 files) plus ~37,417 lines in `yggdrasilfx/` (in-tree SceneFX fork). Version `1.1.0`.
- **License & status:** MIT (`LICENSE`, Copyright © 2026 bdcstudios, Noctalia, Yggdrasil Authors); active.
- **Foundation / base:** Near-verbatim rebranded fork/sync of [Umbriel](umbriel.md) (wlroots 0.20 + `yggdrasilfx`, Meson, `nlohmann/json`, `cairo`/`pangocairo`, `xkbcommon`, `pixman`, `libinput`, `libeis`, on-demand XWayland).
- **Repository:** https://lab.braxton.onl/braxton/yggdrasil
- **Scope:** Tracks Umbriel directly; both repositories are at version `1.1.0` with identical `src/` file trees (393 files). After normalizing `umbriel`/`noctalia` to `yggdrasil`/`bdcstudios`, only 21 files in `src/` differ, and sampled diffs (`src/config/keybind_parse.h`, `src/core/log.h`, `src/output/output.cpp`, `src/view/presented_crop.h`, `src/scene/cheatsheet_rows.h`, `src/wlr.h`) are clang-format line wraps and include-sort changes from the longer brand name. Commit `d08ce67` (`sync: report config-dump base values in consistent form per key`) mirrors Umbriel's `34c6ef0`. Even `CONTRIBUTING.md:3` still contains a find-and-replace artifact ("Yggdrasil shares its conventions with yggdrasil").

## Ideas worth taking

Because Yggdrasil currently mirrors Umbriel line-for-line in code, every substantive idea is evaluated in [umbriel.md](umbriel.md). The verified standouts also present here:

- **Tracking Yggdrasil separately from Umbriel.** `reject` *(until it diverges functionally)*.
  - Reviewing both clones doubles effort with no distinct technical ideas yet; follow `umbriel` as upstream and revisit Yggdrasil only if its commit history diverges.
- **Energy-first `EffectLedger`, pre-compiled `EffectRegistry`, pure `TabState`, `EventPacer`, and prefix-free `shortcutLabels`.** `consider` *(same verdicts and details as `umbriel.md`)*.
  - Verified present in identical form (renamed namespace `yggdrasil::`) in `src/scene/effect_ledger.h`, `src/scene/effect_registry.h`, `src/layout/tab_state.h`, `src/server/event_pacer.h`, and `src/overview/shortcut_labels.h`.
- **Well-structured contributor and harness rules.** `consider` *(good reference for `tam-pane` testing discipline)*.
  - `CONTRIBUTING.md` enforces picking the cheapest test tier first (pure unit tests before live compositor harness checks) and explicitly forbids wall-clock `sleep` waits in favor of `yggdrasil settle` and deterministic `clock-freeze`/`clock-advance <ms>` IPC commands.
  - Source: `CONTRIBUTING.md:54-95`.

## Things to avoid

- **Same architecture drawbacks as Umbriel.**
  - ~150k total lines across C++23 `src/` and hard-forked `yggdrasilfx/`, multi-thousand-line files, heavy library stack (`wlroots-0.20`, `tomlplusplus`, `nlohmann/json`, `cairo`/`pangocairo`, `xkbcommon`, `libeis`, XWayland), and no embedded scripting language (`SCOPE.md`).
- **Maintaining a rebranded sync fork by text substitution.**
  - Mechanical renaming leaves churn across 387+ files and small artifacts (such as `CONTRIBUTING.md:3` and header include-order diffs) on every upstream sync, inflating diff noise.

## Where to look

- See [umbriel.md](umbriel.md) for the full design breakdown.
- `CONTRIBUTING.md` (lines 1–120: sync workflow, test-tier discipline, and deterministic clock/settle harness rules)
- `SCOPE.md` (matches Umbriel's scope charter)
- `LICENSE` (explicitly credits Noctalia alongside bdcstudios and Yggdrasil Authors)
- `src/layout/tab_state.h` (identical to Umbriel aside from `namespace yggdrasil`)
