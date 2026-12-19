# musca

*Starter notes from known design, CSV metadata, and repository summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** X11; manual frame tiling with per-group independent layouts and stacking/floating mode.
- **Language / config / size:** C (configured via text commands / `config.h`); size not measured.
- **License & status:** GPL-3.0; archived (0.9.24, 2009).
- **Foundation / base:** Xlib (CSV notes foundation unknown; maintainer fork uses standard X11 build).
- **Repository:** `https://github.com/enticeing/musca` (maintainer fork).
- **Scope:** Lightweight WM by Sean Pringle blending `ratpoison` manual frames with `dwm`-style minimalism, dynamically created/destroyed **groups** (isolated workspace+layout sets), and a **stacking/floating mode**.

## Ideas worth taking

- **Per-workspace / per-group independent layout mode.** `consider` `tam-pane 0.8.42` already has 4 layouts and 9 tags; ensuring each tag view can cleanly remember its preferred layout (e.g., `scroller` on tag 1, `master` on tag 2, `monocle` on tag 3) captures Musca's best UX insight without adopting manual frame splitting.
- **Dedicated stacking/floating fallback mode.** `adopt` (already covered by floating windows and scratchpad in `tam-pane 0.8.42`).
- **Dynamic arbitrary-named group creation/destruction.** `reject` Fixed 9 tags keep keybindings, mental model, and `tam-dock` rendering compact and predictable.

## Things to avoid

- **Recompile-only `config.h` tuning for day-to-day prefs.** `tam-pane` uses sandboxed Lua 5.5 + IPC so users do not rebuild the compositor to tweak bindings or rules.

## Where to look

- `https://github.com/enticeing/musca` (archived maintainer fork).
