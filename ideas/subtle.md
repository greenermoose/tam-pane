# subtle

*Starter notes from known design, CSV metadata, and repository summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** X11; manual grid placement using customizable **gravities** plus tags/views.
- **Language / config / size:** C core with Ruby configuration, extension API (`subtlext`), and bar widgets (*sublets*); size not measured.
- **License & status:** GPL-2.0; archived/defunct.
- **Foundation / base:** Xlib.
- **Repository:** `https://github.com/MinasMazar/subtle` (mirror).
- **Scope:** Grid-based manual tiler dividing the screen into configurable named **gravities** (default 3×3 grid, numpad-friendly) combined with regex-driven window tagging and view routing.

## Ideas worth taking

- **Named grid gravities (3×3 / fractional slot presets) for floating windows.** `consider` While manual grid placement is less fluid than `tam-pane 0.8.42`'s 4 tiled layouts for normal work, borrowing subtle's **gravity** concept strictly for **floating / scratchpad window positioning** (e.g., center, top-right, bottom-half, 60%×60%) is clean, declarative, and predictable.
- **Regex/rule-based tag routing.** `adopt` (standard window-rule pattern compatible with `tam-pane`'s 9 tags and Lua 5.5 config).
- **Ruby runtime & bundled bar widgets (*sublets*).** `reject` Ruby is far heavier than sandboxed Lua 5.5, and bar widgets belong in the separate `tam-dock` process, not inside the compositor.

## Things to avoid

- **Mandatory manual grid placement for every window.** Constantly assigning cells via numpad/gravities slows dynamic multi-window workflows compared to `dwindle`/`master`/`scroller`/`monocle`.
- **Embedding a heavyweight scripting runtime + widget system.** Keep `tam-pane` small (C17 + Lua 5.5) and keep status widgets out-of-process in `tam-dock`.

## Where to look

- `https://github.com/MinasMazar/subtle` (mirror repository) and `https://subtle.de/`.
