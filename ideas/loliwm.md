# loliwm

*Starter notes from known design, CSV metadata, and repository summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** Wayland; dynamic tiling.
- **Language / config / size:** Primarily C (early experimental Cloudef codebase; size not measured).
- **License & status:** License not verified; historical (2014).
- **Foundation / base:** `wlc` lineage (early Wayland compositor predecessor to `orbment`).
- **Repository:** `https://github.com/Cloudef/loliwm`
- **Scope:** Early experimental Wayland tiling compositor by Cloudef, preceding `orbment` and the broader `wlc` era.

## Ideas worth taking

- **None beyond established lineage.** `reject` Its historical value lies in catalyzing `wlc` and `orbment`; its dynamic tiling concepts are already well represented and refined in `tam-pane 0.8.42` (`dwindle`/`master`/`scroller`/`monocle`).

## Things to avoid

- **Early-Wayland wrapper coupling.** Built against the obsolete `wlc` stack and early Wayland protocol drafts rather than modern DRM/KMS + `libinput` + Mesa.

## Where to look

- `https://github.com/Cloudef/loliwm` (historical repository).
