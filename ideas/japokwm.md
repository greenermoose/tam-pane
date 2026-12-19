# japokwm

*Starter notes from known design, CSV metadata, and repository summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** Wayland; dynamic tiling.
- **Language / config / size:** C; configured via a layout configuration (3D array); size not measured.
- **License & status:** BSD-2-Clause; archived (2023).
- **Foundation / base:** `wlroots`, `dwl` fork.
- **Repository:** `https://github.com/itsjakobx/japokwm`
- **Scope:** Dynamic Wayland compositor extending `dwl` with user-definable window layouts encoded as a 3-dimensional array in configuration.

## Ideas worth taking

- **Data-driven custom layouts via declarative tables.** `reject` While describing arbitrary geometries in a 3D array lets users avoid editing C code, `tam-pane 0.8.42` already provides 4 focused layouts (`dwindle`/`master`/`scroller`/`monocle`) and a sandboxed Lua 5.5 layer if future extensibility is ever wanted. A raw 3D coordinate array is brittle to read, validate, and resize dynamically.

## Things to avoid

- **Raw 3D-array layout DSL.** Encoding tiling geometry as nested numeric arrays sacrifices readability and makes edge cases (gaps, aspect ratios, odd window counts, multi-monitor scale) hard to debug compared to explicit layout algorithms or clear Lua helpers.
- **`wlroots` dependency.** `tam-pane` deliberately avoids `wlroots`, `pixman`, `xkbcommon`, and XWayland.

## Where to look

- `https://github.com/itsjakobx/japokwm` (archived repository).
