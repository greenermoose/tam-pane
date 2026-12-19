# Slate (SanarDE)

*Notes from repository/docs checked via web search (2026-12-19) — repository itself (`git.nuros.org/sanarde/slate`) is a restricted/self-hosted Forgejo instance not indexed in detail; notes combine search context with starter CSV metadata. Verify directly against source before acting on anything.*

## What it is

- **Protocol & tiling style:** Both (per CSV metadata: Smithay Wayland + own X11 backend); floating-first with per-workspace tiling.
- **Language / config / size:** Rust (per CSV metadata); configured via `slate.conf` (per CSV); exact line count and internal layout not verifiable via web search.
- **License & status:** Exact license not confirmed for `slate` specifically (NurOS ecosystem components commonly use AGPL-3.0 or GPL-3.0 while Smithay itself is MIT/Apache-2.0); status unknown / obscure/new (per CSV — distinct from macOS `jigish/slate` and unrelated Fedora/Hyprland "Slate" desktops).
- **Foundation / base:** Smithay (Wayland) + own X11 backend (per CSV metadata; not independently confirmed in search hits).
- **Repository:** https://git.nuros.org/sanarde/slate
- **Scope:** Window manager/compositor developed for NurOS's SanarDE desktop environment, aiming at floating-first ergonomics with opt-in per-workspace tiling.

## Ideas worth taking

- **Per-workspace / per-tag tiling mode switching.** `adopt` (already in `tam-pane 0.8.42`).
  - Mixing different behaviors across workspaces (here floating-first with per-workspace tiling) is already covered cleanly by `tam-pane 0.8.42`, which remembers each of its 4 layouts (`dwindle`, `master`, `scroller`, `monocle`) per tag plus a floating scratchpad.
- **Clear naming/disambiguation note.** (Process note, not a feature.)
  - Do not confuse `sanarde/slate` with macOS `jigish/slate` or unrelated Linux desktop rices named Slate.

## Things to avoid

- **Assuming maturity or copying design details from an inaccessible, unverified repo.** Verify activity, license (especially AGPL-3.0 implications), and architecture directly before taking any idea seriously.
- **Smithay + dual X11/Wayland backend complexity.** `tam-pane` is Wayland-only C17 on `libtam` + Mesa + direct `libinput` (no Rust/Smithay, no X11/XWayland).

## Where to look

- Repository: https://git.nuros.org/sanarde/slate (requires access to NurOS Forgejo)
- Related ecosystem referenced in search results: NurOS / SanarDE (`NurOS-Linux` on GitHub)
