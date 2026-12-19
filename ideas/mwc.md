# mwc

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, dynamic tiling ("master wayland compositor" — horizontal master row up to `master_count`, secondary vertical stack, plus floating and fullscreen; designed for wide/ultrawide monitors).
- **Language, config & size:** Language not explicitly confirmed in returned search snippets (built on C-ecosystem `wlroots`/`scenefx`); plain-text config with hot-reload on save and regex window rules. Exact line count not confirmed via web search.
- **License & status:** MIT License; active/recent status uncertain (search also surfaces `nikoloc/mwc` alongside batch URL `dqrk0jeste/mwc` — verify which repo is current canonical upstream before citing code).
- **Foundation/base:** `wlroots` (18.0+) + `SceneFX` (0.2+).
- **Repository:** `https://github.com/dqrk0jeste/mwc` *(search results also referenced `https://github.com/nikoloc/mwc` by Darko Nikolić — note discrepancy to verify).*
- **Scope:** Simple, predictable master-stack compositor with directional navigation/swapping, multi-monitor workspaces, IPC for status bars, desktop portal integration, and opt-in SceneFX effects (animations, opacity, rounded corners, drop shadows, configurable blur) that can be completely disabled.

## Ideas worth taking

- **All visual effects strictly opt-in and completely disableable.** `adopt` *(already Tamlinux's principle: energy-first, idle desktop draws no frames, effects behind a narrow interface)*.
  - Keeping blur, shadows, animations, and rounding off by default (or behind one clean switch) lets users trade eye candy for battery life and predictability.
- **Config hot-reload on save.** `adopt` *(already in `tam-pane`, live Lua 5.5 reload since 0.1.4)*.
- **Multiple masters (`master_count`) arranged cleanly on wide/ultrawide displays.** `adopt` *(compare with `tam-pane`'s existing `master` layout; verify horizontal-master orientation option if useful on wide monitors)*.
  - Stacking masters horizontally up to `master_count` before spilling extras into a vertical stack is well-suited to ultrawide panels.
- **Directional focus and window swapping.** `adopt` *(core tiling ergonomics in `tam-pane`)*.

## Things to avoid

- **`SceneFX` dependency baked into compositor rendering.** Even when effects are toggled off, linking and tracking `SceneFX` + `wlroots` versions creates maintenance churn. `tam-pane` uses Mesa (EGL/GLES2/GBM) directly on `libtam` with effects behind a narrow interface.
- **Regex library dependency for window rules.** `tam-pane` avoids pulling in PCRE2 just to match window rules; Lua pattern matching (under the wall-clock deadline watchdog) handles rule matching without an extra C library.
- **Unverified upstream repo split (`dqrk0jeste/mwc` vs `nikoloc/mwc`).** Confirm the canonical URL before referencing commits or source paths.

## Where to look

- `https://github.com/dqrk0jeste/mwc` (batch URL; verify against `https://github.com/nikoloc/mwc` rename/mirror)
- `README` and config docs for `master_count`, blur/effect toggles, and hot-reload rules
