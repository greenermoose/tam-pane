# Tabby

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Both historically (X11 through v1.0, rewritten from scratch as a Wayland compositor); manual/custom tabbed-tiling layouts defined via `.algo` text files.
- **Language / config / size:** Language not explicitly confirmed in search results (CSV marks unknown); configured via executable config script using `tabby-cmd` shebang/IPC plus `.algo` layout files; exact line count not checked via web search.
- **License & status:** Exact license not confirmed in search results (verify directly in the Fossil repository before copying any code); status unknown (per CSV; AUR package `tabby-fossil` exists).
- **Foundation / base:** `wlroots` (per Arch AUR `tabby-fossil` search results; X11 stack retired after v1.0).
- **Repository:** https://code.jessemcclure.org/tabby/ (self-hosted Fossil SCM)
- **Scope:** Lightweight tabbed-tiling Wayland compositor designed around companion tools: `tabby-bar` (titles as center tabs plus left/right status segments), `tabby-cmd` (config script execution and IPC), and `tabby-bg` (layer-shell wallpaper).

## Ideas worth taking

- **Declarative `.algo` coordinate layout definitions.** `consider`.
  - Expressing custom tiling geometries as compact numeric slot tables indexed by window count lets users author custom arrangements cleanly without touching C layout code. Interesting lightweight concept alongside `tam-pane`'s 4 built-in pure C17 layouts (`dwindle`, `master`, `scroller`, `monocle`).
- **Modular companion tools (`tabby-bar`, `tabby-cmd`, `tabby-bg`) instead of one monolith.** `adopt` (already in `tam-pane 0.8.42` via `tam-dock` and `tam-pane msg`, D287).
  - Keeping bar rendering and wallpaper outside the compositor matches Tamlinux's split between `tam-pane` and `tam-dock`.
- **Tab-focused title bar model.** `consider`.
  - Showing window titles as clickable tabs in an external bar (for `monocle` or stacked clients) is a neat UI pattern for `tam-dock` to display when multiple windows share a slot, without putting tab chrome inside `tam-pane`.

## Things to avoid

- **Shebang config execution via IPC (`tabby-cmd`).** Running an unrestricted external script as config risks blocking/unbounded side effects compared with `tam-pane`'s embedded, budgeted, non-blocking Lua 5.5 sandbox.
- **`wlroots` dependency.** Conflicts with `tam-pane`'s own Wayland server on `libtam` + Mesa + direct `libinput`.
- **Unverified license / sparse docs.** Verify license directly in Fossil before reusing any code or exact file layouts.

## Where to look

- Repository: https://code.jessemcclure.org/tabby/
- Companion tools cited in project docs: `tabby-bar`, `tabby-cmd`, `tabby-bg`, `.algo` files
- Packaging reference cited in search results: Arch AUR `tabby-fossil`
