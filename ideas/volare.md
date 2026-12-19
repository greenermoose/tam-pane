# volare

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; manual tabbed tiling modeled on `Notion` / `Ion` (batch metadata notes static frames where new windows open as tabs; search results confirm tabbed tiling focus).
- **Language, config & size:** C, Meson build system; Sway/i3-like text config lineage (from batch notes). Exact line count and current bootstrap status not verified via search.
- **License & status:** MIT License (reported by LinuxLinks; verify root `LICENSE` in repository). Status: fork/branch of Sway; active cadence not confirmed via search.
- **Foundation / base:** Sway fork on `wlroots`, plus `json-c`, `pango`, and `cairo` (consistent with its Sway base).
- **Repository:** `https://codeberg.org/raboof/volare`
- **Scope:** Brings `Notion`-style static tabbed frames onto Wayland by modifying Sway rather than writing a compositor from scratch.

## Ideas worth taking

- **Tabbed frames as a first-class option where windows do not auto-resize.** `consider` *(after `tam-pane 0.8.42` or as a future layout mode)*.
  - `tam-pane 0.8.42` covers full-window stacking via `monocle` (plus `dwindle`, `master`, `scroller`). If Fred ever wants grouped tabs inside a single frame, a `Notion`-style tabbed frame avoids resizing neighboring windows when opening a child tool.

## Things to avoid

- **Forking Sway and inheriting its heavy dependency stack.** Bringing along `wlroots`, `json-c`, `pango`, and `cairo` (for tab bars/rendering) directly conflicts with `tam-pane 0.8.42`'s minimal `libtam` + Mesa + `libinput` stack and plain Make build.
- **Manual static frames as the sole tiling model.** Static frames require upfront layout setup; `tam-pane` prioritizes dynamic layouts remembered per tag.
- **JSON IPC (`json-c`) and Pango/Cairo text rendering in core.** `tam-pane` uses line-based Unix-socket IPC (`tam-pane msg`) and keeps heavy rendering/bar UI out of the compositor (separate `tam-dock`).

## Where to look

- `https://codeberg.org/raboof/volare` (repository README, `LICENSE`, and Meson build)
- `notion.md` (upstream `Notion` design concept that `volare` adapts to Wayland)
