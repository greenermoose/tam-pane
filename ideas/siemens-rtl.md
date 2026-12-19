# Siemens RTL

*Starter notes from known design and CSV metadata; no verified public repository (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11 (R2/R3); dynamic automatic tiling.
- **Language / config / size:** Unknown; historical research system (1988).
- **License & status:** Proprietary/research paper era; historical (1988).
- **Foundation / base:** SINIX / early X11.
- **Repository:** None; no public source repository found.
- **Scope:** Textbook early automatic window placement, scaling, and tiling manager documented by Ellis Cohen and A. Berman (*"Automatic strategies in the Siemens RTL tiled window manager"*, 1988).

## Ideas worth taking

- **Automatic non-overlapping placement/resizing as a default.** `adopt` (foundational principle already embodied by `tam-pane 0.8.42`'s dynamic layouts `dwindle`/`master`/`scroller`/`monocle`).
- **Explicit priority/shrinking policies for constrained screens.** `consider` Its historical research explored automatic shrinking/desizing strategies when too many windows compete for space — `tam-pane` largely solves this more predictably today via `scroller` overflow and 9 tags.

## Things to avoid

- **Opaque automatic heuristics that silently shrink windows below usability.** Predictable layouts (`scroller`, `master`, `dwindle`, `monocle`) plus explicit floating scratchpad beat clever heuristics that surprise the user.

## Where to look

- Historical; no verified public repository. (Literature reference: Ellis Cohen & A. Berman, 1988, *"Automatic strategies in the Siemens RTL tiled window manager"*.)
