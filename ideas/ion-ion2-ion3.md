# Ion (Ion2/Ion3)

*Starter notes from known design, CSV metadata, and historical summary check (2026-12-19); no canonical repository cloned.*

## What it is

- **Protocol & tiling style:** X11; manual tiling with split frames, each tabbed.
- **Language / config / size:** C core with Lua configuration/scripting (from Ion2 onward); size not measured.
- **License & status:** Artistic (Ion1), LGPL (Ion2/early Ion3), then restrictive custom LGPL variant (later Ion3); archived/stopped 2009. Community fork `Notion` continues under LGPL.
- **Foundation / base:** Xlib.
- **Repository:** No canonical upstream repo; original project page `https://tuomov.iki.fi/software/ion/`.
- **Scope:** Influential keyboard-centric manual tiler by Tuomo Valkonen combining `PWM`-style tabbed frames with static split regions, nested workspaces, and deep Lua extensibility.

## Ideas worth taking

- **C core with Lua configuration/scripting.** `adopt` (already in `tam-pane 0.8.42` via sandboxed Lua 5.5 — Ion pioneered this exact pairing in tiling WMs).
- **Named scratchpad frames.** `adopt` (already in `tam-pane 0.8.42` via the floating scratchpad).
- **Static manual split frames + mandatory per-frame tabs.** `reject` Rigid manual split trees demand constant micro-management compared to `tam-pane`'s 4 dynamic/scrolling layouts (`dwindle`/`master`/`scroller`/`monocle`) and 9 tags, and per-frame tab bars add chrome overhead.

## Things to avoid

- **Custom/non-standard redistribution licenses.** Ion3's restrictive custom license fragmented packaging and forced the `Notion` fork; stick to clear, standard open-source licensing.
- **Rigid frame-hierarchy state that breaks on monitor unplug.** Dynamic layouts over tag sets adapt far more cleanly to hotplug and varying aspect ratios.

## Where to look

- `https://tuomov.iki.fi/software/ion/` (historical site) and `https://notionwm.net/` (LGPL community continuation).
