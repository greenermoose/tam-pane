# LabFyre

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, hybrid stacking and tiling (soft fork of `labwc`, Openbox-inspired, adding tiling layout support).
- **Language, config & size:** C; XML config (`rc.xml` inherited from `labwc`) plus Openbox theme compatibility. Exact line count not confirmed via web search.
- **License & status:** GPL-2.0 (inherited from `labwc`'s GPL-2.0-only license; verify repo LICENSE directly before reusing any code); maintenance status unknown.
- **Foundation/base:** `wlroots`, soft fork of `labwc`.
- **Repository:** `https://github.com/FyreX-opensource-design/labFyre`
- **Scope:** Modular stacking + tiling compositor aiming to avoid heavy desktop toolkits (GTK/Qt), adding shell-script control and custom device/application keybinds on top of `labwc`.

## Ideas worth taking

- **Toolkit-free modularity.** `adopt` *(already Tamlinux's design: C17 `tam-pane` + separate native `tam-dock` without GTK/Qt dependencies inside the compositor)*.
- **Per-device / per-application keybind scoping.** `consider` *(check whether `tam-pane`'s Lua keybind API needs per-device or app-id filtering beyond current bindings)*.
  - Allowing bindings to vary by focused application or input device helps laptops with external keyboards or specialized tools.

## Things to avoid

- **XML configuration (`rc.xml`) and shell-script control hooks.** XML is verbose and error-prone to edit by hand, and shelling out for compositor control reintroduces blocking/quoting hazards compared to sandboxed Lua 5.5 + `tam-pane msg`.
- **Soft-forking a large stacking compositor (`labwc`) to bolt on tiling.** Inheriting stacking-first assumptions and `wlroots` dependencies makes layout purity harder to keep than `tam-pane`'s pure layout modules.
- **Openbox theme compatibility.** Adds theme-parsing surface and bitmap/titlebar dependencies unrelated to `tam-pane`'s minimal aesthetic.

## Where to look

- `https://github.com/FyreX-opensource-design/labFyre` (README and fork diff vs `labwc`)
- `tam-pane/ideas/labwc.md` for upstream `labwc` baseline notes
