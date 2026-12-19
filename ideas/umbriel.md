# Umbriel

*Notes from source: https://github.com/noctalia-dev/umbriel, read at commit `34c6ef0` (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, hybrid per-workspace tiling (`scrolling`, `dwindle`, `master`, `stacking`) with tab groups, scratchpads, and an interactive overview.
- **Language, config & size:** C++23 with live-reloaded TOML (`tomlplusplus`); ~111,781 lines in `src/` (393 files) plus ~37,412 lines in `umbrielfx/` (in-tree SceneFX fork). Version `1.1.0`.
- **License & status:** MIT (`LICENSE`, Copyright © 2026 Umbriel Authors); active.
- **Foundation / base:** wlroots 0.20 + in-tree `umbrielfx` (hard fork of SceneFX), Meson, `nlohmann/json`, `cairo`/`pangocairo`, `xkbcommon`, `pixman`, `libinput`, `libeis`, and on-demand XWayland.
- **Repository:** https://github.com/noctalia-dev/umbriel
- **Scope:** Compositor for the Noctalia desktop shell covering productivity and gaming (HDR, VRR, tearing, direct scanout, explicit sync, GLSL effect presets) while explicitly excluding bars/panels, scripting, and plugins (`SCOPE.md`).

## Ideas worth taking

- **Energy-first `EffectLedger` gating effect frames.** `consider` *(strong fit for `tam-pane`'s energy-first design and narrow effects interface)*.
  - Tracks opaque owner identities per output with `{output, visible, readsTime, advancing}`. Hot paths check `eligible(output)` before scheduling any frame, and suspended/hidden/static (`speed = 0`, `animated = false`) effects count as `0` — zero idle frames drawn.
  - Source: `src/scene/effect_ledger.h` (60 lines).
- **Pre-compiled `EffectRegistry` with cached failure and no render-time I/O.** `consider` *(matches `tam-pane`'s narrow effects interface)*.
  - Reads shader source text into the resolved config (capped at `kShaderSourceLimit = 256 KiB` in `src/config/effects.h:59`), compiles only at startup/reload/renderer-recovery (never inside a render callback), and caches failed compiles as `null` with a diagnostic so broken shaders cannot spam retries per frame.
  - Source: `src/scene/effect_registry.h` (148 lines), `src/config/effects.h` (124 lines).
- **Pure `constexpr` `TabState` / `ColumnTabs`.** `consider` *(if `tam-pane` adds tabbed stacks/columns)*.
  - Tracks tabbing purely by row index (`rowInserted`, `rowErased`, `rowsSwapped`, `clamp`) with zero window pointers, keeping active-tab selection invariant across layout mutations and easy to unit test. Hidden tabs stay mapped and receive suspended state so clients stop drawing.
  - Source: `src/layout/tab_state.h` (322 lines), `docs/user/tab-groups.md`.
- **Prefix-free favorite-first shortcut labels.** `consider` *(after 0.8.42, for overview jump mode or chord overlay hints)*.
  - Assigns single favorite keys first; only when `count > keys.size()` does it consume the *least-favorite* keys from the back as prefixes for 2-key labels. Simple, deterministic, 34 lines.
  - Source: `src/overview/shortcut_labels.h`, `src/overview/shortcut_labels.cpp` (34 lines).
- **Coalescing `EventPacer` for IPC subscriptions.** `consider` *(evaluate for `tam-pane`'s IPC event bursts)*.
  - Emits the first change after a quiet interval on the next idle pass, then merges bursts during `intervalMs` into one final-state emission when the timer expires. Prevents pointer drags or rapid commits from flooding bar subscribers.
  - Source: `src/server/event_pacer.h` (45 lines).
- **Single-source-of-truth IPC event table and `settle` frame wait.** `consider` *(helpful for headless tests and `tam-pane msg`)*.
  - Keeps event bitmasks and names in one `kEventNames` array so subscription parsing and `--help` never drift, and adds a `FrameWait` (`Drawn`/`Settled`) barrier for race-free test scripts instead of `sleep`.
  - Source: `src/server/ipc.h:26-44,75-92`.
- **Direct scanout diagnostics with counters and first-blocker reason.** `consider` *(useful observability pattern)*.
  - Tracks `commits`, `scanout_commits`, and `commit_seq` plus an explicit reason enum (`disabled`, `composited`, `effects`, `color_conversion`, `software_cursor`, `rejected`, etc.) and adds a `vrr = "fullscreen_any"` mode to avoid modeset flicker when switching workspaces away from a fullscreen game.
  - Source: `docs/user/display-features.md:1-100`.
- **TTY stderr/stdout redirect to prevent VT write livelocks.** `consider` *(worth checking in `tam-pane`'s logging startup)*.
  - Redirects fd 1/2 away from a TTY (e.g. greetd on `/dev/tty1`) so synchronous VT console writes from a per-frame library error cannot stall the compositor main thread.
  - Source: `src/core/log.h:58-67`.
- **Shared action-group ordering between cheatsheet overlay and `msg --help`.** `consider` *(fits `tam-pane`'s one-handed chord overlay)*.
  - `fixedGroupOrder()` drives both the on-screen cheatsheet and CLI help from one table. Also worth noting `ConfigBanner`: errors stay up until dismissed, warnings auto-hide.
  - Source: `src/scene/cheatsheet_rows.h:63-70`, `src/scene/config_banner.h` (46 lines).
- **Explicit written `SCOPE.md` and single-threaded event loop rule.** `adopt` *(already matches `tam-pane`'s engineering discipline)*.
  - Clearly states what is out of scope (shell widgets, plugins, scripting, threading the event loop) and requires checking whether a feature belongs outside the compositor first.
  - Source: `SCOPE.md`.

## Things to avoid

- **Massive C++23 codebase and hard-forked SceneFX.**
  - ~112k lines in `src/` plus ~37k in `umbrielfx/` is nearly 150k lines to maintain across wlroots bumps, with individual files far past `tam-pane`'s `<= ~800`-line limit (`src/overview/overview.cpp` 4,652 lines, `src/workspace/workspace.cpp` 3,638, `src/output/output.cpp` 2,883, `src/server/actions.cpp` 2,731).
- **Heavy dependency stack.**
  - Links `wlroots-0.20`, `tomlplusplus`, `nlohmann/json`, `cairo`/`pangocairo`, `pixman`, `xkbcommon`, `libeis`, and XWayland. `tam-pane` uses C17 + plain Make + `libtam` + Mesa + direct `libinput` + Lua 5.5 + line-based IPC.
- **No scripting language (TOML only).**
  - Umbriel deliberately omits embedded scripting (`SCOPE.md`); `tam-pane` requires sandboxed Lua 5.5 for dynamic rules, bindings, and hooks.
- **Opt-in visual sprawl (audio-reactive borders, cursor trails, screen shaders).**
  - Cool presets in `docs/user/effects.md`, but keeping them first-class invites GPU wakeups and shader maintenance outside `tam-pane`'s energy-first core (only worth considering strictly behind a narrow, off-by-default interface).

## Where to look

- `SCOPE.md` (explicit scope boundaries)
- `src/scene/effect_ledger.h` (energy-first idle gating for effects)
- `src/scene/effect_registry.h` and `src/config/effects.h` (up-front compilation and cached failures)
- `src/layout/tab_state.h` (pure `constexpr` tab group state machine)
- `src/overview/shortcut_labels.h` and `src/overview/shortcut_labels.cpp` (prefix-free jump labels)
- `src/server/event_pacer.h` (coalescing event emission)
- `src/server/ipc.h` (`kEventNames` table and `FrameWait`)
- `src/scene/config_banner.h`, `src/scene/cheatsheet.h`, `src/scene/cheatsheet_rows.h`
- `src/core/log.h` (TTY write livelock guard)
- `src/server/color_manager.h` (color description tracking)
- `docs/user/display-features.md` (direct scanout diagnostics and `vrr = "fullscreen_any"`)
- `docs/user/tab-groups.md` and `docs/user/effects.md`
