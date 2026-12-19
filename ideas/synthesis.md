# Tiling Window Manager Ideas Synthesis

*Survey completed 2026-12-19 from [tiling-window-managers-linux-2026-12-19.csv](tiling-window-managers-linux-2026-12-19.csv) against `tam-pane 0.8.42`.*

This file gathers the best ideas, cautionary lessons, and catalog corrections across all **168 tiling window managers** in `tam-pane/ideas/`:

- **Protocol breakdown:** 66 Wayland, 7 Both, 74 X11, 21 Borderline.
- **Evidence depth:** **17 source-read** (Tier 1: 2 local clones in `~/Code/cf-compositors/` + 15 temporary shallow clones inspected and deleted), **97 repository/docs checked via web search**, and **54 starter/unverified notes** (including 17 CSV entries with no verified public repo plus a handful of unindexed self-hosted Git instances).
- **Important:** Research and recommendations here do **not** approve implementation. Every item below is a proposal for Fred to weigh against `arch/principles.md`, `ROADMAP.md`, and the option to do nothing.

---

## Baseline: Already in `tam-pane 0.8.42`

Before ranking new ideas, do not re-propose what `tam-pane` already ships:

- **Stack & structure:** C17, plain Make, zero global state, small single-purpose modules, pure layout trees, own Wayland server on `libtam` + Mesa (`EGL`, `GLES2`, `GBM`) + direct `libinput` (no wlroots, pixman, xkbcommon, or XWayland).
- **Layouts & tags:** 4 layouts sharing one interface (`dwindle`, `master`, `scroller`, `monocle`) remembered per tag, 9 tags with Set / Mirror / Omarchy multi-display modes, and a floating scratchpad (influenced by [MangoWM](mangowm.md), [Hyprland](hyprland.md), [dwl](dwl.md), [dwm](dwm.md), [niri](niri.md), and [xmonad](xmonad.md)).
- **Scripting & IPC:** Embedded Lua 5.5 with instruction budget, wall-clock deadline (including pattern matching), memory cap, non-blocking calls only, dispatchers-as-values, event hooks, window rules, live reload with last-good preservation, line-based Unix-socket IPC (`tam-pane msg`), and a one-handed chord composer/overlay (influenced by [Hyprland](hyprland.md), [awesome](awesome.md), [Qtile](qtile.md), [sway](sway.md), [bspwm](bspwm.md), and [i3](i3.md)).
- **Shell & power:** Separate `tam-dock` bar/menu/panels (Quickshell and Hyprland retired under D287), idle desktop draws no frames, configurable idle DPMS blanking/wake, and optional GLES visual effects behind a narrow interface (influenced by [cosmic-comp](cosmic-comp.md), [wayfire](wayfire.md), and [labwc](labwc.md)).

---

## Top Recommended New Ideas (Ranked Shortlist)

These are the strongest ideas **not yet fully realized** in `tam-pane 0.8.42` that fit C17, zero global state, small modules, non-blocking Lua, minimal dependencies, separate `tam-dock`, and energy-first design. *Do nothing* remains a valid choice whenever a feature lacks a real daily-driver pain point.

1. **Three-state `RenderDemand` (`Suspended` / `CaptureOnly` / `Displayed`)** — [neferwl](neferwl.md) *(source-read)*
   - Cap off-screen, uncaptured windows at 1 FPS frame callbacks while keeping captured windows at output cadence, and suspend even captured windows on lock or DPMS off. Directly strengthens `tam-pane`'s energy-first goal with minimal code.
2. **`EffectLedger` idle-frame gating & cached shader failures** — [umbriel](umbriel.md) *(source-read)*
   - Gate effect-driven redraws on `{output, visible, readsTime, advancing}`, compile shaders up front, and cache compile failures so there is zero render-time disk I/O or runaway redraw loops.
3. **Hardened Unix-socket IPC hygiene + inode-checked stale probing** — [ionwl](ionwl.md), [somewm](somewm.md) *(source-read)*
   - Enforce `0600` socket (warn if dir not `0700`), verify `SO_PEERCRED`, remove stale sockets only on `ConnectionRefused` + matching inode check so a live sibling's socket is never unlinked, enforce length caps, use `MSG_DONTWAIT | MSG_NOSIGNAL` on final sends, and bound shutdown flush newest-first.
4. **`wait-idle` / `FrameWait` barrier & decaying `DamageVisualizer`** — [scoot](scoot.md) *(web)*, [umbriel](umbriel.md), [jay](jay.md) *(source-read)*
   - Add an IPC/test barrier that blocks until no redraws occur for a quiet window (e.g., 200 ms) so headless tests and screenshots never use `sleep`, plus a debug-only decaying damage overlay to verify idle desktops draw nothing.
5. **DPMS idle-blank ownership, anti-lockout wake, and clamshell handling** — [ionwl](ionwl.md) *(source-read)*, [fenriz](fenriz.md) *(web)*
   - Tighten wake logic so it wakes *all* outputs if zero remain powered (no blind typing), confines pointer off darkened outputs, and automatically disables the internal laptop panel when the lid closes with an external display attached.
6. **Centralized client quirks table** — [jay](jay.md) *(source-read)*
   - Keep real-world Wayland client workarounds (e.g., immediate configure for launchers, min/max bugs) in one tiny table keyed by `app_id` instead of scattering hacks across layout and shell modules.
7. **Typed LuaLS editor stubs (`tp.meta.lua`) + external IPC reload error reporting** — [pinnacle](pinnacle.md), [miracle-wm](miracle-wm.md) *(source-read)*, [duckwm](duckwm.md) *(web)*
   - Ship `tp.meta.lua` stubs for the versioned `tp` API, plus `set_last_error`/`take_last_error` surfaced over `tam-pane msg` so `tam-dock` (zero toolkit bloat inside `tam-pane`) displays Lua reload errors cleanly.
8. **Deferred C-to-Lua event queues & reload state preservation** — [scroll](scroll.md), [somewm](somewm.md), [pinnacle](pinnacle.md), [fht-compositor](fht-compositor.md), [cwc](cwc.md) *(source-read)*
   - Queue C-to-Lua callbacks with ref-counted targets to prevent dangling pointers or re-entrant C/Lua stacks; track `has_transient_layout_changes` and preserve tag assignments across live reloads instead of resetting transient state.
9. **Pure small-geometry wins: `activate_prev_column_on_removal`, carousel math, `TabState`, and favorite-first `shortcutLabels`** — [niri](niri.md), [miracle-wm](miracle-wm.md), [umbriel](umbriel.md), [scroll](scroll.md) *(source-read)*
   - Small, pointer-free pure functions that drop straight into unit-tested modules: neighbor focus retention when closing a column, two-pass scroller math, pure index-only tab groups (if tabs are ever added), and 34-line prefix-free favorite-first jump labels for overview/chords.
10. **Low-cost ergonomics worth selective evaluation** — [cagebreak](cagebreak.md), [hikari](hikari.md), [subtle](subtle.md), [taowm](taowm.md), [howm](howm.md), [vwl](vwl.md), [stilch](stilch.md), [paperwm](paperwm.md)
    - `--bs`-style privacy flag redacting window titles from IPC dumps ([cagebreak](cagebreak.md)); focus-or-spawn marks ([hikari](hikari.md)); named 3×3 floating/scratchpad gravities ([subtle](subtle.md), [quicktile](quicktile.md), [gtile](gtile.md)); optional Caps Lock low-strain chord trigger ([taowm](taowm.md)) with visible operator+motion feedback ([howm](howm.md)); `-c <config>` startup flag for isolated test runs ([turtile](turtile.md)); and ultrawide virtual outputs with `x_mm`/`y_mm` cursor continuity ([vwl](vwl.md), [scroll](scroll.md), [stilch](stilch.md)).

---

## Synthesis by Topic

### 1. Layouts & Spatial Tiling Models
- **Scrolling columns (`scroller`)**: Confirmed across a strong lineage from [EndlessWM](endlesswm.md) (Wayland/`wlc`, pre-`niri`), [PaperWM](paperwm.md), and [hwm](hwm.md) to [niri](niri.md), [MangoWM](mangowm.md), [scroll](scroll.md), [scoot](scoot.md), [Softcore](softcore.md), [TideWM](tidewm.md), and [Umbriel](umbriel.md). Best refinements: `activate_prev_column_on_removal` ([niri](niri.md)), pure two-pass carousel math ([miracle-wm](miracle-wm.md)), `center_mode` / `peek_width` ([somewm](somewm.md)), and 3-finger `libinput` swipe scrolling ([newm](newm.md), [PaperWM](paperwm.md)).
- **Binary / dwindle / arena trees**: [fht-compositor](fht-compositor.md) implements a flat arena-allocated BSP/spiral tree that is easy to unit test and avoid pointer churn; [zwm](zwm.md) adds clean BSP flip/swap; [MangoWM](mangowm.md) offers proportional 1/N insert/remove; [Hyprland](hyprland.md) covers `smart_split` and `preserve_split`.
- **Static & tabbed frames**: [Ion](ion-ion2-ion3.md), [Notion](notion.md), [IonWL](ionwl.md), [volare](volare.md), and [Tabby](tabby.md) keep neighbor geometry frozen when windows open/close. Useful reference if Fred ever wants tab groups; [Umbriel](umbriel.md)'s pure `constexpr` `TabState`/`ColumnTabs` and [sway](sway.md)'s non-overlapping title-bar rects are the cleanest building blocks.
- **Declarative / small-count / parametric layouts**: [doWM](dowm.md) count-indexed templates, [Tabby](tabby.md) `.algo` files, [plwm](plwm.md) `nrows(N)`/`ncols(N)`, and [spectrwm](spectrwm.md) multi-column stacks are interesting if `scroller` ever needs fixed grid presets on ultrawides.
- **Infinite 2D/3D canvases & physics**: [newm](newm.md), [newm-atha](newm-atha.md), [TideWM](tidewm.md) Ocean, [UWWM](uwwm.md), [fwm](fwm.md) (Box2D), and [clotting](clotting.md) trade predictability and low idle power for novelty — keep them out of core `tam-pane`.

### 2. Tags, Workspaces & Virtual Outputs
- **32-bit tag masks** ([dwm](dwm.md), [dwl](dwl.md), [river](river.md), [MangoWM](mangowm.md)) remain the cleanest fit for `ext-workspace` state and multi-tag unions.
- **Per-tag remembered layout mode** ([musca](musca.md), [MangoWM](mangowm.md), [wingo](wingo.md), [Tiling Shell](tiling-shell.md)) is already in `tam-pane 0.8.42`.
- **Virtual outputs for ultrawide/4K displays**: [vwl](vwl.md), [scroll](scroll.md), and [stilch](stilch.md) subdivide physical monitors cleanly without fighting core layout code; `vwl`'s `x_mm`/`y_mm` physical cursor continuity is a sharp detail.
- **Special / background layers & borrowed views**: [hikari](hikari.md)'s persistent sheet `0` and borrowed views (`x @ y`), [Hyprland](hyprland.md)'s special workspaces, [PaperWM](paperwm.md)'s `winprops` scratch layer, [instantWM](instantwm.md)'s edge-anchored scratchpads, and [euclid-wm](euclid-wm.md)/[FrankenWM](frankenwm.md)'s per-view minimized stacks offer clean comparisons against `tam-pane`'s existing floating scratchpad.
- **Pure zipper state testing**: [xmonad](xmonad.md)'s `StackSet` zipper and [penrose](penrose.md)'s pure-state "diff and render" architecture reinforce `tam-pane`'s zero-global-state pure layout modules.

### 3. Configuration, Scripting, IPC & External WM Protocols
- **Lua safety & ergonomics**: [Hyprland](hyprland.md)'s watchdog (adopted), [pinnacle](pinnacle.md)'s `tp.meta.lua` stubs and `take_last_error`, [cwc](cwc.md)'s state-barrier reload, [somewm](somewm.md)'s pre-exec static config scanner and deferred event queue, [Mezzaluna](mezzaluna.md)'s `Pre`/`Post` lifecycle hooks (`ViewMapPre`, `ViewUnmapPost`), [duckwm](duckwm.md)'s LuaLS stubs, and [awesome](awesome.md)'s `ruled` table design.
- **IPC design**: [ionwl](ionwl.md) socket hardening, [somewm](somewm.md) inode probe, [scoot](scoot.md) `wait-idle`, [umbriel](umbriel.md) single-table event names + `FrameWait`, [fenriz](fenriz.md) separate read-only event socket, [TideWM](tidewm.md) `subscribe`/`perf`/`doctor`, [herbstluftwm](herbstluftwm.md) `attr`/`watch`, [Cagebreak](cagebreak.md) `--bs` title privacy flag, and [fht-compositor](fht-compositor.md) typed schema + diffed subscriptions.
- **External WM split (`river-window-management-v1`)**: [river](river.md) now separates compositor mechanics from window management via nine custom `river-*-v1.xml` protocols (while [river-classic](river-classic.md) preserves the older monolithic model). Worth studying as protocol art, though `tam-pane` owns its window management directly in C + sandboxed Lua without extra round-trips or custom protocol sprawl.
- **Other config languages**: YAML/TOML/RON/KDL (`miracle-wm`, `leftwm`, `niri`, `umbriel`, `vivarium`), Guile/Common Lisp/Prolog (`dwl-guile`, `stumpwm`, `mahogany`, `clfswm`, `plwm`), Python (`qtile`, `ionwl`, `newm`, `tritium`), and `config.h` recompile (`dwm`, `dwl`, `monsterwm`, `hwm`) all validate Fred's choice of embedded, budgeted, live-reloaded **Lua 5.5** (and **no Python**, Plan 68).

### 4. Window Ergonomics, Rules, Chords & Session Lifecycle
- **Swallow**: [MangoWM](mangowm.md) remains the cleanest reference if terminal swallowing is ever wanted.
- **Marks & focus-or-spawn**: [hikari](hikari.md) marks that focus an existing window or spawn its command if unassigned map cleanly to a tiny Lua helper; [i3](i3.md)/[swayward](swayward.md) marks are lightweight targeting primitives.
- **Modal routing & chords**: [exwm](exwm.md) `line-mode`/`char-mode`, [howm](howm.md) visible operator+motion grammar, [taowm](taowm.md) Caps Lock modifier trigger, [Cagebreak](cagebreak.md)/[i3](i3.md) named modes, and [LabFyre](labfyre.md) per-device/per-app bind scoping all inform `tam-pane`'s existing chord composer.
- **Rule ergonomics & defaults**: [spectrwm](spectrwm.md) `quirk[Class:instance:name]` flags, [FrankenWM](frankenwm.md) borderless `monocle` default, [cage](cage.md) transient dialog stacking over a single maximized surface, [vwl](vwl.md) centered child dialogs, [wmderland](wmderland.md) safe boot defaults when no config exists, [leftwm](leftwm.md) separating personal config from themes, and [turtile](turtile.md) `-c <config>`.
- **Session restore & layout snapshots**: [scroll](scroll.md) named layout snapshots and [fwm](fwm.md) compact session restore are clean `consider` options if persistence across restarts is desired.
- **Screencast security**: [niri](niri.md) dynamic screencast target/block-out and [neferwl](neferwl.md) inode-verified capture allowlist + unhideable 2 px indicator.

### 5. Rendering, Color Management, HDR, VRR, Direct Scanout & Energy
- **Idle power & frame pacing**: [neferwl](neferwl.md) `RenderDemand` (1 FPS off-screen uncaptured), [umbriel](umbriel.md) `EffectLedger` + `EventPacer`, [dwl](dwl.md)/[cwc](cwc.md) visibility-gated idle inhibitors (an occluded window should not inhibit idle!), [niri](niri.md)/[fht-compositor](fht-compositor.md) VRR `FrameClock`, and [weston](weston.md) strict damage-driven rendering.
- **Direct scanout & fullscreen**: [gamescope](gamescope.md) single-client direct scanout and [umbriel](umbriel.md) direct-scanout counters/reasons + `vrr = "fullscreen_any"`.
- **HDR & color management**: [jay](jay.md) (parametric HDR/`wp_color_manager_v1`), [neferwl](neferwl.md) (Vulkan DRM/KMS HDR/VRR), and [umbriel](umbriel.md) are the primary references if HDR ever becomes a target on Mesa/GLES.
- **Atomic configure transactions**: [sway](sway.md), [dwl](dwl.md) (bounded resize snapshots/ghosts), and [jay](jay.md) (dual `transaction-timeout` + `configure-timeout`) prevent visual tearing during layout changes.
- **Nested dev/test backend**: [foxwhale](foxwhale.md) (clean wire vs protocol split + headless backend) and [gamescope](gamescope.md) validate `tam-pane`'s existing headless/nested test flow.

### 6. Visuals, Borders & Overviews
- **Overviews**: [MangoWM](mangowm.md) jump labels, [niri](niri.md) zoomed-out strip, [scroll](scroll.md) continuous scaling, and [PaperWM](paperwm.md) on-demand minimap. Keeping them opt-in and zero-cost when closed respects idle power.
- **Borders**: [vindle](vindle.md)/[swindle](swindle.md) double borders and [instantWM](instantwm.md) focus/sticky color coding are cheap clarity upgrades inside `tam-pane`'s narrow effects interface.

### 7. Architecture, Safety, Testing & Maintenance Lessons
- **Teardown & overflow safety**: [dwl](dwl.md) explicit teardown order (`listeners -> clients -> backend -> display -> scene`), `applybounds()` overflow-safe clamping, and non-blocking stdout status guard.
- **Logging safety**: [umbriel](umbriel.md) TTY redirect livelock guard (`src/core/log.h`) and explicit `SCOPE.md` boundary document ([sway](sway.md) conservative scope).
- **Deterministic testing**: [yggdrasil](yggdrasil.md)/[umbriel](umbriel.md) `CONTRIBUTING.md` no-`sleep` test barriers (`settle`, `clock-freeze`/`clock-advance`), [ionwl](ionwl.md) witnessed-invariant testing, and [niri](niri.md) property/snapshot tests.
- **Why owning `libtam` pays off**: [way-cooler](way-cooler.md) (2020 postmortem), [taiwins](taiwins.md) (migrated off `libweston`/`wlroots` to internal lib), [tiley](tiley.md) (stalled on Louvre v3), [velox](velox.md) (`swc`), [EndlessWM](endlesswm.md) (`wlc`), [vivarium](vivarium.md)/[waymonad](waymonad.md)/[cardboard](cardboard.md)/[kiwmi](kiwmi.md) (stalled behind `wlroots` churn), and [bismuth](bismuth.md)/[forge](forge.md)/[pop-shell](pop-shell.md) (broken by host-shell upgrades) all validate owning a small C17 stack on `libtam` + Mesa + direct `libinput`.

---

## Recurring Anti-Patterns (`reject`)

- **Build-locked / `dlopen` native plugins:** [Hyprland](hyprland.md), [cwc](cwc.md), [wayfire](wayfire.md), [orbment](orbment.md), [jay](jay.md) (`libloading` config). Breaks on every upgrade and crashes the compositor on plugin faults.
- **Unsandboxed scripting, blocking calls, or remote `eval`:** [Hyprland](hyprland.md) (`io.popen`/`os.execute`), [scroll](scroll.md) (no watchdog on `luaL_openlibs`), [dwl-guile](dwl-guile.md), [kiwmi](kiwmi.md), [mahogany](mahogany.md), [somewm](somewm.md) (LGI + `SIGALRM`/`siglongjmp`), [ionwl](ionwl.md) (embedded Python, violates Plan 68).
- **In-compositor shells, bars, toolkits & widgets:** [denial](denial.md) (Flutter/Dart), [awesome](awesome.md), [somewm](somewm.md), [otto](otto.md), [softcore](softcore.md), [uwwm](uwwm.md), [fwm](fwm.md), [wmfs-wmfs2](wmfs-wmfs2.md), [nimdow](nimdow.md), [spectrwm](spectrwm.md), [instantWM](instantwm.md), [fht-compositor](fht-compositor.md) (`egui`), [niri](niri.md) (`pangocairo` error banner). Keep UI in `tam-dock`.
- **Destructive live reload:** [pudu](pudu.md) (kills/restarts autostart apps on reload) and [jay](jay.md) (full-replace config footgun).
- **Always-on eye candy / physics / 3D effects:** [chamferwm](chamferwm.md), [fwm](fwm.md) (Box2D), [tidewm](tidewm.md) (water shaders), [pudu](pudu.md) (jelly/blur), [otto](otto.md) (genie anims), [uwwm](uwwm.md) (2.5D/3D), [fht-compositor](fht-compositor.md) (default-on FBO blur).
- **Heavy / redundant parser & runtime dependencies:** JSON/XML/PCRE2/libconfig/Node.js/Python/Glib/gRPC/9P-FUSE for small jobs ([MangoWM](mangowm.md), [pinnacle](pinnacle.md), [turtile](turtile.md), [wmii](wmii.md), [nwm](nwm.md), [qtile](qtile.md), [newm-atha](newm-atha.md)).
- **Huge single files, giant option tables & global state:** [MangoWM](mangowm.md), [scroll](scroll.md) (`layout.c` 5,836 lines), [dwl](dwl.md) (single-file C + conflicting patches).
- **Copying another WM's entire API verbatim or shipping an empty framework:** [way-cooler](way-cooler.md), [waysome](waysome.md), [starwm](starwm.md).
- **Duplicate/rebranded tracking:** [yggdrasil](yggdrasil.md) is currently a near-verbatim rebrand of [umbriel](umbriel.md) (v1.1.0; only formatting diffs after name normalization). Do not track separately unless it diverges functionally.
- **Spawning `sh -c` for config/IPC:** [cagebreak](cagebreak.md), [cardboard](cardboard.md), [doors](doors.md), [labfyre](labfyre.md).

---

## Catalog Corrections & License Flags

Caught while verifying the CSV against live repositories and source code:

- **Factual corrections vs CSV:**
  - [foxwhale](foxwhale.md) does **not** use wlroots — implements its own Wayland wire protocol in Zig.
  - [EndlessWM](endlesswm.md) is **Wayland** (`wlc`), not X11.
  - [coma](coma.md) pivoted away from an X11 WM to an SDL2 tiling terminal emulator.
  - [shod](shod.md) moved from archived GitHub to `codeberg.org/seninha/shod`.
  - [duckwm](duckwm.md) is written in **Zig** (AUR `duckwm-git`).
  - [leftwm](leftwm.md) migrated config from TOML to **RON** (`config.ron`).
  - [dk](dk.md) is verified **XCB**.
  - [labwc](labwc.md) uses **Pango/Cairo** (`pangocairo`) for SSD/menu/OSD titles (corrects old starter note).
  - [yggdrasil](yggdrasil.md) is a near-verbatim rebrand of [umbriel](umbriel.md) at v1.1.0.
  - [radical](radical.md) has a public GitHub repo (`github.com/undesktop/radical`, archived Jan 2026).
  - [mwc](mwc.md) surfaced `nikoloc/mwc` alongside CSV's `dqrk0jeste/mwc` (verify canonical upstream).
  - [doors](doors.md) has GitHub mirror `dy-tea/doors`.
  - [fluorite](fluorite.md) search surfaced cascade/dwm/centered/stacked layouts (scrolling not corroborated).
- **Unindexed / unreachable repos (honestly marked as starter notes):** `clotting`, `g0wm`, `miquland`, `tilewin`, `uwwm`, `swindle`, `vdwl`, `marwind`, `jwm-beamiter`, `flexiflow`, `tabby`, `slate-sanarde`, plus the 16 remaining no-verified-repo entries (`HeroWM`, `Siemens RTL`, `Cambridge Window Manager`, `PWM`, `Ion`, `larswm`, `TrsWM`, `XWEM`, `wmi`, `Bluetile`, `2wm`, `dminiwm`, `zephwm`, `oxwm`, `skarwm`, `Compiz Grid plugin`).
- **License gaps (ideas only — never copy code without verifying root `LICENSE`):** [fluorite](fluorite.md), [snapwm](snapwm.md), [alopex](alopex.md), [fpwm](fpwm.md), [mwm-matteos](mwm-matteos.md) (no standalone license file found); [hwm](hwm.md), [wzrd](wzrd.md), [vindle](vindle.md), [volare](volare.md), [vwl](vwl.md), [peachwm](peachwm.md), [mezzaluna](mezzaluna.md), [monsterwm](monsterwm.md), [radical](radical.md), [tabby](tabby.md), [slate-sanarde](slate-sanarde.md), [cocowm](cocowm.md), [taiwins](taiwins.md), [loliwm](loliwm.md), [tiley](tiley.md), [stilch](stilch.md), [swindle](swindle.md) (exact SPDX license unconfirmed via search).
- **Contribution note:** [river](river.md) maintains a strict No LLM/AI contribution policy (irrelevant to reading/ideas since `tam-pane` never posts upstream, noted for awareness).

---

## Complete 168-Entry Index

| Project | Protocol | Tier | Evidence | Status | Lead idea / verdict |
| --- | --- | :---: | --- | --- | --- |
| [Cagebreak](cagebreak.md) | Wayland | 2 | repo/web | active | Single command grammar shared by config and IPC (`adopt`) |
| [Cardboard](cardboard.md) | Wayland | 2 | repo/web | unknown | Horizontal scrollable strip with off-screen overflow (`adopt`) |
| [clotting](clotting.md) | Wayland | 2 | repo/web | unknown | Infinite canvas mode alongside tiling (`adopt`) |
| [CwC](cwc.md) | Wayland | 1 | source-read | active | State-barrier live Lua reload (`adopt`) |
| [Denial](denial.md) | Wayland | 2 | repo/web | unknown | Zero-copy DMA-BUF texture import into the compositor scene (`adopt`) |
| [doors](doors.md) | Wayland | 2 | repo/web | active | Clean split between compositor actions and CLI control (`doorsctl`) (`adopt`) |
| [dwl](dwl.md) | Wayland | 1 | source-read | active | Small size as a design rule (`adopt`) |
| [dwl-guile](dwl-guile.md) | Wayland | 2 | repo/web | unknown | Evaluating expressions against a running compositor (`dwl-guile -e` / live socket) (`adopt`) |
| [fenriz](fenriz.md) | Wayland | 2 | repo/web | active | Separate command/state socket and read-only event socket (`FENRIZ_SOCKET` + `FENRIZ_EVENT_SOCKET`) (`adopt`) |
| [fht-compositor](fht-compositor.md) | Wayland | 1 | source-read | active | Arena-allocated BSP/spiral tree with pure unit tests (`adopt`) |
| [Fireplace](fireplace.md) | Wayland | 3 | starter/unverified | historical (2017) | Library/policy separation for compositor mechanics (`consider`) |
| [foxwhale](foxwhale.md) | Wayland | 2 | repo/web | unknown | First-class headless backend (`adopt`) |
| [G0wm](g0wm.md) | Wayland | 2 | repo/web | unknown | Minimal `dwl`-style dynamic tiling and tags (`adopt`) |
| [HeroWM](herowm.md) | Wayland | 3 | starter/unverified | unknown, in progress | None beyond established lineage (`reject`) |
| [hikari](hikari.md) | Wayland | 2 | repo/web | active continuation | Sheet `0` (persistent background layer underneath active sheets) (`consider`) |
| [Hyprland](hyprland.md) | Wayland | 1 | source-read | active | Dwindle split rules (`adopt`) |
| [IonWL](ionwl.md) | Wayland | 1 | source-read | active | DPMS blank/restore ownership and anti-lockout wake (`adopt`) |
| [japokwm](japokwm.md) | Wayland | 3 | starter/unverified | archived (2023) | Data-driven custom layouts via declarative tables (`reject`) |
| [Jay](jay.md) | Wayland | 1 | source-read | unknown, likely active | Proof that a compositor can own its whole stack (`adopt`) |
| [kiwmi](kiwmi.md) | Wayland | 2 | repo/web | unknown, slow | Mechanism/policy split with Lua scripting (`adopt`) |
| [LabFyre](labfyre.md) | Wayland | 2 | repo/web | unknown | Toolkit-free modularity (`adopt`) |
| [loliwm](loliwm.md) | Wayland | 3 | starter/unverified | historical (2014) | None beyond established lineage (`reject`) |
| [mahogany](mahogany.md) | Wayland | 2 | repo/web | unknown, pre-alpha | Clean C "heart" backend separated from high-level policy (`adopt`) |
| [MangoWM](mangowm.md) | Wayland | 1 | source-read | active | Tags with one layout tree per tag (`adopt`) |
| [Mezzaluna](mezzaluna.md) | Wayland | 2 | repo/web | unknown | Neovim-inspired Lua API with explicit pre/post lifecycle hooks (`ViewMapPre`, `ViewUnmapPost`) (`consider`) |
| [miquland](miquland.md) | Wayland | 2 | repo/web | unknown | Hot-reloadable configuration (`adopt`) |
| [miracle-wm](miracle-wm.md) | Wayland | 1 | source-read | active | Pure, two-pass carousel/overview layout (`adopt`) |
| [mwc](mwc.md) | Wayland | 2 | repo/web | unknown | All visual effects strictly opt-in and completely disableable (`adopt`) |
| [NeferWL](neferwl.md) | Wayland | 1 | source-read | active, early alpha | Explicit three-state window render demand (`RenderDemand`) (`adopt`) |
| [newm](newm.md) | Wayland | 3 | starter/unverified | archived, unmaintained | Touchpad-first gesture navigation for scrolling layouts (`adopt`) |
| [newm-atha](newm-atha.md) | Wayland | 2 | repo/web | unknown | Overview mode showing all windows at once (`adopt`) |
| [niri](niri.md) | Wayland | 1 | source-read | active | Scrollable tiling (`adopt`) |
| [orbment](orbment.md) | Wayland | 3 | starter/unverified | historical (2016) | Dynamic native C plugin architecture (`reject`) |
| [Otto](otto.md) | Wayland | 2 | repo/web | unknown | Per-workspace mode switch between tiling and floating (`adopt`) |
| [PeachWM](peachwm.md) | Wayland | 2 | repo/web | unknown | Core layout trio (`dwindle`, `master`, `monocle`) + floating (`adopt`) |
| [pinnacle](pinnacle.md) | Wayland | 1 | source-read | active | A typed, documented Lua API with editor stubs (`adopt`) |
| [pudu](pudu.md) | Wayland | 2 | repo/web | unknown | Intentionally pure Wayland (no XWayland) (`adopt`) |
| [radical](radical.md) | Wayland | 3 | starter/unverified | archived | Decoupling desktop components from the compositor (`adopt`) |
| [river](river.md) | Wayland | 1 | source-read | active | Tags as 32-bit masks, also used for "focused" and "occupied" in status protocols (`adopt`) |
| [river-classic](river-classic.md) | Wayland | 2 | repo/web | active, early development | Complete CLI control (`riverctl` model) (`adopt`) |
| [scoot](scoot.md) | Wayland | 2 | repo/web | active | `wait-idle` pacing primitive in IPC (`adopt`) |
| [scroll](scroll.md) | Wayland | 1 | source-read | active | Named layout snapshots ("spaces") (`consider`) |
| [Softcore](softcore.md) | Wayland | 2 | repo/web | unknown, pre-release | On-screen guide panel for multi-key chords (`adopt`) |
| [somewm](somewm.md) | Wayland | 1 | source-read | active | Inode-checked Unix-socket probing before unlinking (`adopt`) |
| [stilch](stilch.md) | Wayland | 2 | repo/web | unknown, alpha | Virtual outputs (subdividing or spanning physical monitors) (`consider`) |
| [Sway](sway.md) | Wayland | 1 | source-read | active | A precise IPC with subscriptions (`adopt`) |
| [SwayFX](swayfx.md) | Wayland | 2 | repo/web | unknown, likely active | Narrow effects boundary between scene state and GLES2 shaders (`adopt`) |
| [swayward](swayward.md) | Wayland | 2 | repo/web | unknown | Reusing proven backend/protocol layers while swapping only layout logic (`adopt`) |
| [swindle](swindle.md) | Wayland | 2 | repo/web | active | Zero built-in bar or desktop widgets (`adopt`) |
| [Taiwins](taiwins.md) | Wayland | 3 | starter/unverified | historical (2020) | Lua configuration over a C compositor core (`adopt`) |
| [TideWM](tidewm.md) | Wayland | 2 | repo/web | unknown | Live layout switching without closing windows (`adopt`) |
| [tileWin](tilewin.md) | Wayland | 2 | repo/web | unknown | Clear, explicit mode switching between tiling and floating (`consider`) |
| [tiley](tiley.md) | Wayland | 2 | repo/web | unknown | Custom shaders isolated for border/corner styling (`adopt`) |
| [turtile](turtile.md) | Wayland | 2 | repo/web | unknown | Clean Unix-socket CLI (`ttcli`) with structured, script-friendly output (`adopt`) |
| [Umbriel](umbriel.md) | Wayland | 1 | source-read | active | Energy-first `EffectLedger` gating effect frames (`adopt`) |
| [UWWM](uwwm.md) | Wayland | 2 | repo/web | unknown | Pairing small C compositor core with Lua scripting (`adopt`) |
| [vdwl](vdwl.md) | Wayland | 2 | repo/web | unknown | No project-specific ideas verified yet (`consider`) |
| [Velox](velox.md) | Wayland | 2 | repo/web | dormant | Shared tags across monitors (`xmonad`-style steal-on-select) (`consider`) |
| [vindle](vindle.md) | Wayland | 2 | repo/web | unknown | Dwindle layout with 9 bitmask tags and external shell/bar (`adopt`) |
| [Vivarium](vivarium.md) | Wayland | 2 | repo/web | unknown | `xmonad`-inspired layout semantics without a compiler toolchain (`adopt`) |
| [volare](volare.md) | Wayland | 2 | repo/web | unknown, bootstrap | Tabbed frames as a first-class option where windows do not auto-resize (`consider`) |
| [vwl](vwl.md) | Wayland | 2 | repo/web | unknown | Virtual outputs splitting one physical monitor into named regions (`adopt`) |
| [Way Cooler](way-cooler.md) | Wayland | 2 | repo/web | archived (ended 2020) | The lesson of why it stalled: do not copy another WM's entire API at once (`adopt`) |
| [waymonad](waymonad.md) | Wayland | 2 | repo/web | unknown | Honest scoping: inspired by `xmonad`, not a drop-in clone (`adopt`) |
| [Waysome](waysome.md) | Wayland | 3 | starter/unverified | historical (2014) | Explicit command/event IPC for external scripting (`adopt`) |
| [Yggdrasil](yggdrasil.md) | Wayland | 1 | source-read | active | Tracking Yggdrasil separately from Umbriel (`consider`) |
| [FlexiFlow](flexiflow.md) | Both | 2 | repo/web | unknown | Shared Lua configuration decoupling layout policy from backend mechanics (`adopt`) |
| [fwm](fwm.md) | Both | 2 | repo/web | active | Live IPC with event streaming (`fwmctl`) (`adopt`) |
| [instantWM](instantwm.md) | Both | 2 | repo/web | active | Own Wayland backend without `wlroots` or `smithay` (`adopt`) |
| [JWM (beamiter)](jwm-beamiter.md) | Both | 2 | repo/web | unknown, no stable release | Direct DRM/KMS backend ownership without a compositor framework (`adopt`) |
| [Qtile](qtile.md) | Both | 2 | repo/web | active | A wide layout catalogue (`adopt`) |
| [Slate (SanarDE)](slate-sanarde.md) | Both | 2 | repo/web | unknown | Per-workspace / per-tag tiling mode switching (`adopt`) |
| [Tabby](tabby.md) | Both | 2 | repo/web | unknown | Declarative `.algo` coordinate layout definitions (`adopt`) |
| [2wm](2wm.md) | X11 | 3 | starter/unverified | historical (2010) | Stripping out unused state for extreme simplicity (`consider`) |
| [adwm](adwm.md) | X11 | 2 | repo/web | active | Drag-and-swap tiled window reordering (`adopt`) |
| [Alopex](alopex.md) | X11 | 3 | starter/unverified | unknown | Tabbed grouping within a tiled slot (`adopt`) |
| [awesome](awesome.md) | X11 | 2 | repo/web | active | The closest model for `tam-pane`'s Lua side: tags, clients, and screens exposed as Lua objects with signals (`adopt`) |
| [Bluetile](bluetile.md) | X11 | 3 | starter/unverified | historical (0.6, 2011) | Sensible zero-config defaults with discoverable controls (`consider`) |
| [bspwm](bspwm.md) | X11 | 2 | repo/web | active | Binary space partitioning with "preselection" (`adopt`) |
| [Cambridge Window Manager](cambridge-window-manager.md) | X11 | 3 | starter/unverified | historical (late 1980s) | None beyond established lineage (`reject`) |
| [catwm](catwm.md) | X11 | 3 | starter/unverified | dormant (v0.3, 2019) | Readable, hackable baseline (`adopt`) |
| [chamferwm](chamferwm.md) | X11 | 3 | starter/unverified | dormant | Programmable border/decoration styling (within strict limits) (`adopt`) |
| [CLFSWM](clfswm.md) | X11 | 3 | starter/unverified | dormant | Same window visible in multiple logical views (`adopt`) |
| [cocowm](cocowm.md) | X11 | 3 | starter/unverified | unknown | Explicit column model (`acme` lineage) (`adopt`) |
| [coma](coma.md) | X11 | 3 | starter/unverified | unknown | Keyboard-driven minimalism (`adopt`) |
| [darwintiler](darwintiler.md) | X11 | 3 | starter/unverified | unknown | Zero external dependency builds (`adopt`) |
| [dk](dk.md) | X11 | 2 | repo/web | active | Zero built-in UI extras (no bar, no font renderer) (`adopt`) |
| [dminiwm](dminiwm.md) | X11 | 3 | starter/unverified | dormant (2013) | Hard SLOC budget discipline (`adopt`) |
| [doWM](dowm.md) | X11 | 2 | repo/web | active | Count-indexed custom tiling templates (1..N windows) (`adopt`) |
| [duckwm](duckwm.md) | X11 | 2 | repo/web | active | Graph-based tiling model as a spatial concept (`consider`) |
| [dwm](dwm.md) | X11 | 2 | repo/web | active | Tags as bitmasks (`adopt`) |
| [echinus](echinus.md) | X11 | 3 | starter/unverified | archived/defunct | Runtime text configuration without recompiling (`adopt`) |
| [EndlessWM](endlesswm.md) | X11 | 3 | starter/unverified | unknown, proof of concept | Preferred-width horizontal strip scrolling (`adopt`) |
| [euclid-wm](euclid-wm.md) | X11 | 3 | starter/unverified | dormant | Per-view minimized window stack (`adopt`) |
| [EXWM](exwm.md) | X11 | 2 | repo/web | active | Modal input routing (`line-mode` vs `char-mode`) (`consider`) |
| [fensterchef](fensterchef.md) | X11 | 3 | repo/web | unknown | Keyboard-first, ratpoison-inspired ergonomics (`adopt`) |
| [Fluorite](fluorite.md) | X11 | 2 | repo/web | active | Centered master and cascade layouts as reference (`adopt`) |
| [fpwm](fpwm.md) | X11 | 3 | starter/unverified | dormant/unknown | Rapid prototyping of tiling math in a high-level script (`consider`) |
| [FrankenWM](frankenwm.md) | X11 | 3 | starter/unverified | dormant (no releases since 2020) | Borderless monocle by default (`adopt`) |
| [goomwwm](goomwwm.md) | X11 | 3 | repo/web | unknown | Fast keyboard-driven floating placement and tagging (`adopt`) |
| [herbstluftwm](herbstluftwm.md) | X11 | 2 | repo/web | active | Tags not bound to one monitor (`consider`) |
| [howm](howm.md) | X11 | 3 | starter/unverified | unknown | Composable operator + motion key grammar (chords/modes) (`adopt`) |
| [hwm](hwm.md) | X11 | 3 | repo/web | unknown | Niri-style scrolling columns built with dwm-level simplicity (`adopt`) |
| [i3](i3.md) | X11 | 2 | repo/web | active | Documentation quality (`adopt`) |
| [Ion (Ion2/Ion3)](ion-ion2-ion3.md) | X11 | 3 | starter/unverified | archived (stopped 2009) | C core with Lua configuration/scripting (`adopt`) |
| [kranewm](kranewm.md) | X11 | 3 | starter/unverified | unknown | Strict protocol standards compliance (`adopt`) |
| [larswm](larswm.md) | X11 | 3 | starter/unverified | archived (7.5.3, 2004) | Two-track primary + stacked secondary column (`adopt`) |
| [LeftWM](leftwm.md) | X11 | 2 | repo/web | active | Display-server-agnostic pure layout library (`leftwm-layouts` pattern) (`adopt`) |
| [marwind](marwind.md) | X11 | 3 | starter/unverified | unknown | None verified |
| [meow](meow.md) | X11 | 3 | repo/web | unknown | Synthesizing small best-of ideas from dwm/i3/ragnar into a minimal C core (`adopt`) |
| [monsterwm](monsterwm.md) | X11 | 3 | starter/unverified | dormant/unknown | Shipped default config template (`config.def.h` pattern) (`adopt`) |
| [musca](musca.md) | X11 | 3 | starter/unverified | archived (0.9.24, 2009) | Per-workspace / per-group independent layout mode (`adopt`) |
| [mwm (Matteo's)](mwm-matteos.md) | X11 | 3 | repo/web | unknown | Minimal C tiling WM paired with a tiny dedicated IPC client (`mwmc`) (`adopt`) |
| [nimdow](nimdow.md) | X11 | 2 | repo/web | active beta | Shipping a complete documented default config (`config.default.toml`) (`consider`) |
| [Notion](notion.md) | X11 | 2 | repo/web | active | Non-resizing frames / predictable geometry when opening windows (`adopt`) |
| [nwm](nwm.md) | X11 | 3 | starter/unverified | dormant | Clean event bridge from C core to sandboxed scripting (`adopt`) |
| [oxwm](oxwm.md) | X11 | 3 | starter/unverified | unknown | Embedded Lua configuration (`adopt`) |
| [plwm](plwm.md) | X11 | 3 | repo/web | unknown | Declarative, rule-oriented layout and window policy (`adopt`) |
| [PWM](pwm.md) | X11 | 3 | starter/unverified | historical (1999–2001) | Tabbed frames / grouping multiple windows in one slot (`consider`) |
| [Ragnar](ragnar.md) | X11 | 3 | repo/web | unknown | Scratchpads and runtime config reload (`adopt`) |
| [ratpoison](ratpoison.md) | X11 | 3 | starter/unverified | dormant (1.4.9, 2017) | Single prefix key / chord model for zero keybinding collisions (`adopt`) |
| [sara](sara.md) | X11 | 3 | starter/unverified | unknown | External hotkey / command dispatch boundary (`bspwm` idea) (`adopt`) |
| [sdorfehs](sdorfehs.md) | X11 | 3 | starter/unverified | dormant/unknown | Prefixed/modal chord entry (`Ctrl+a` lineage) (`adopt`) |
| [shod](shod.md) | X11 | 3 | starter/unverified | unknown | Drag-to-tab / drag-to-tile affordances for pointer users (`consider`) |
| [Siemens RTL](siemens-rtl.md) | X11 | 3 | starter/unverified | historical (1988) | Automatic non-overlapping placement/resizing as a default (`adopt`) |
| [skarwm](skarwm.md) | X11 | 3 | starter/unverified | unknown | Unified tiling + scrollable layout model with IPC (`adopt`) |
| [Snapwm](snapwm.md) | X11 | 3 | starter/unverified | dormant | Reloadable configuration without restarting the WM (`adopt`) |
| [spectrwm](spectrwm.md) | X11 | 2 | repo/web | active | Explicit user-defined quirks/rules (`quirk[Class:instance:name]`) (`adopt`) |
| [StarWM](starwm.md) | X11 | 3 | starter/unverified | dormant, discontinued (2022) | Honest README status signaling (`adopt`) |
| [StumpWM](stumpwm.md) | X11 | 2 | repo/web | active | Every keybinding maps to a named command (`adopt`) |
| [subtle](subtle.md) | X11 | 3 | starter/unverified | archived/defunct | Named grid gravities (3×3 / fractional slot presets) for floating windows (`adopt`) |
| [sxwm](sxwm.md) | X11 | 2 | repo/web | active | Live config reload without restarting the WM (`adopt`) |
| [taowm](taowm.md) | X11 | 3 | starter/unverified | dormant (2013) | Caps Lock as a dedicated compositor modifier / chord layer (`consider`) |
| [tritium](tritium.md) | X11 | 3 | starter/unverified | dormant (2015) | None beyond `Ion`/`PWM` tabbed frames (`reject`) |
| [TrsWM](trswm.md) | X11 | 3 | starter/unverified | historical/unknown | None beyond established lineage (`reject`) |
| [Wingo](wingo.md) | X11 | 3 | starter/unverified | dormant | Composable IPC commands and Unix-socket client (`wingo-cmd`) (`adopt`) |
| [wmderland](wmderland.md) | X11 | 3 | repo/web | unknown | Explicit i3-style BSP split containers (`adopt`) |
| [WMFS / WMFS2](wmfs-wmfs2.md) | X11 | 3 | starter/unverified | archived/defunct | Structured, readable section-based config (`adopt`) |
| [wmi](wmi.md) | X11 | 3 | starter/unverified | historical (2003–2009) | Modal keyboard ergonomics (`vi`-style modes) (`consider`) |
| [wmii](wmii.md) | X11 | 3 | starter/unverified | dormant/defunct | Dynamic tags instead of rigid single-home workspaces (`adopt`) |
| [worm](worm.md) | X11 | 3 | repo/web | dormant/unknown | Tag-based workspaces with gaps and struts (`adopt`) |
| [wzrd](wzrd.md) | X11 | 3 | repo/web | unknown | Explicit protocol-compliance framing (ICCCM/EWMH analogue) (`adopt`) |
| [xmonad](xmonad.md) | X11 | 2 | repo/web | active | Pure layout functions, given a rectangle and windows, returning rectangles (`adopt`) |
| [xoat](xoat.md) | X11 | 3 | repo/web | unknown | Opinionated, minimal dynamic tiling rules (`adopt`) |
| [XWEM](xwem.md) | X11 | 3 | starter/unverified | historical (2.1, 2005) | Unified editor/WM chord ergonomics (`adopt`) |
| [zephwm](zephwm.md) | X11 | 3 | starter/unverified | unknown | Direct low-level protocol access without heavy wrapper stacks (`adopt`) |
| [zwm](zwm.md) | X11 | 2 | repo/web | active | Per-desktop layout selection with small footprint (`adopt`) |
| [Bismuth](bismuth.md) | Borderline | 3 | repo/web | borderline | Familiar dwm/i3-like automatic tiling ergonomics for users coming from full DEs (`adopt`) |
| [Cage](cage.md) | Borderline | 3 | repo/web | borderline | Minimal, readable single-purpose C Wayland compositor (`adopt`) |
| [Compiz Grid plugin](compiz-grid-plugin.md) | Borderline | 3 | starter/unverified | borderline | Simple half/quarter/third grid placement actions (`consider`) |
| [COSMIC comp](cosmic-comp.md) | Borderline | 2 | repo/web | borderline | Tiling and floating as a per-workspace toggle, (`adopt`) |
| [Enlightenment](enlightenment.md) | Borderline | 2 | repo/web | borderline | Hybrid floating + per-desktop tiling module coexistence (`adopt`) |
| [Forge](forge.md) | Borderline | 2 | repo/web | borderline | Smart gaps (collapsing gaps when a single window fills the workspace) (`consider`) |
| [Gamescope](gamescope.md) | Borderline | 3 | repo/web | borderline | Direct scanout / low-overhead presentation for a single fullscreen client (`consider`) |
| [gTile](gtile.md) | Borderline | 2 | repo/web | borderline | Fast keyboard/preset placement for floating windows (`adopt`) |
| [Krohnkite](krohnkite.md) | Borderline | 2 | repo/web | borderline | Clean layout engine interface decoupled from compositor backends (`adopt`) |
| [KWin](kwin.md) | Borderline | 2 | repo/web | borderline | Scripting window management, (`adopt`) |
| [labwc](labwc.md) | Borderline | 2 | repo/web | borderline | Very careful protocol coverage for a small C codebase (`adopt`) |
| [Matchbox](matchbox.md) | Borderline | 3 | repo/web | borderline | Clean single-fullscreen focus mode for constrained displays (`adopt`) |
| [Mutter](mutter.md) | Borderline | 3 | repo/web | borderline | Clean edge/corner snap affordance for floating windows (`consider`) |
| [PaperWM](paperwm.md) | Borderline | 2 | repo/web | borderline | Horizontally scrollable strip of variable-width columns (`adopt`) |
| [penrose](penrose.md) | Borderline | 2 | repo/web | borderline | Pure state layer with a "diff and render" pass into protocol I/O (`adopt`) |
| [Pop Shell](pop-shell.md) | Borderline | 2 | repo/web | borderline | Modal window-management mode (`Super+Return`) for resize/swap/move (`adopt`) |
| [PyTyle / pytyle1x](pytyle-pytyle1x.md) | Borderline | 3 | repo/web | borderline | Master-stack ergonomics borrowed from XMonad (`adopt`) |
| [QuickTile](quicktile.md) | Borderline | 3 | repo/web | borderline | Cycling preset fractions (e.g., 1/2, 1/3, 2/3) on repeated keypress (`consider`) |
| [Tiling Shell](tiling-shell.md) | Borderline | 2 | repo/web | borderline | Per-workspace/per-monitor layout assignment across mixed scales (`adopt`) |
| [Wayfire](wayfire.md) | Borderline | 2 | repo/web | borderline | Effects as separate units over a stable render interface (`adopt`) |
| [Weston](weston.md) | Borderline | 3 | repo/web | borderline | Authoritative Wayland protocol behavior and edge-case semantics (`adopt`) |
