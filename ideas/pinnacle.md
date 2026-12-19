# Pinnacle

*Notes from source: https://github.com/pinnacle-comp/pinnacle, read at commit `12d0241` (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; AwesomeWM-inspired dynamic tiling with multi-tag windows, per-output tags, customizable layouts, and floating windows.
- **Language, config & size:** Rust (edition 2024, version `0.2.2`); Lua or Rust config running as a separate client over gRPC (`tonic`/`prost`); about 34,100 lines in `src/`, 16,500 in `api/lua/`, 8,800 in `api/rust/`, and 14,100 in `snowcap/` (companion widget toolkit).
- **License & status:** GPL v3 or later (`LICENSE`, `Cargo.toml`); active (also references `niri` for rendering/session inspiration in `README.md`).
- **Foundation / base:** Smithay (pinned git rev), `tokio`, `tonic`, `prost`, `xkbcommon`, `xwayland`, plus `snowcap` over custom protobuf/gRPC APIs.
- **Repository:** `https://github.com/pinnacle-comp/pinnacle`
- **Scope:** AwesomeWM-style tag-and-layout compositor configured externally in Lua or Rust.

## Ideas worth taking

- **A typed, documented Lua API with editor stubs.** `adopt` *(P2; ship `tp.meta.lua` for `tam-pane`)*.
  - `api/lua/pinnacle.lua` and `api/lua/pinnacle/tag.lua` annotate every module, handle, field, parameter, and return type with LuaLS doc comments (`---@class`, `---@field`, `---@param`, `---@return`) plus runnable examples.
  - Source: `api/lua/pinnacle.lua`, `api/lua/pinnacle/tag.lua`.
- **Tags plus Lua, on Wayland.** `consider` *(reference model for `tam-pane`'s 9 tags and Lua 5.5 API)*.
  - Windows carry sets of tags and outputs display one or more tags simultaneously, closely matching `tam-pane`'s tag semantics (`Set`/`Mirror`/`Omarchy`).
  - Source: `src/tag.rs`, `src/layout.rs`.
- **Defunct-tag replacement on config reload.** `consider` *(useful pattern for preserving window placement across live reload)*.
  - `TagInner` tracks a `defunct` flag so reloaded tag definitions replace existing tag slots in place without losing window membership.
  - Source: `src/tag.rs`.
- **Held last config error (`set_last_error` / `take_last_error`).** `consider` *(simple way to surface Lua reload errors to IPC/`tam-dock`)*.
  - Holds the most recent config error in compositor state until a consumer retrieves and clears it.
  - Source: `api/lua/pinnacle.lua`.
- **Configuration in a separate process over gRPC.** `reject` *(in `tam-pane`, Lua 5.5 runs in-process under instruction budget, wall-clock deadline, and memory cap)*.
  - `src/api.rs` bridges gRPC (`tonic`/`tokio`) streams to calloop via oneshot and unbounded channels; heavy and asynchronous compared to in-process budgeted Lua.
  - Source: `src/api.rs`, `Cargo.toml`.

## Things to avoid

- **Out-of-process gRPC + protobuf IPC.** Pulls in `tokio`, `tonic`, `prost`, `hyper-util`, `tower`, and generated protobuf bindings just to configure the compositor (`Cargo.toml`). `tam-pane` uses embedded Lua 5.5 and line-based Unix-socket IPC.
- **Global atomic ID counters and `Arc<Mutex<...>>` tags.** `src/tag.rs` uses a global `TAG_ID_COUNTER` and wraps every tag in `Arc<Mutex<TagInner>>`; `tam-pane` keeps zero global state and single-threaded state ownership.
- **Bundled widget toolkit (`snowcap`) and Xwayland.** `snowcap/` adds ~14,100 lines alongside the compositor; `tam-pane` delegates bars/menus/panels to `tam-dock` and omits XWayland.
- **External Lua dependency searching (`luarocks`).** `api/lua/pinnacle.lua` invokes `pcall(require, "luarocks.loader")` and patches `package.searchers`; `tam-pane` runs sandboxed, non-blocking Lua only.

## Where to look

- `api/lua/pinnacle.lua` and `api/lua/pinnacle/tag.lua` (LuaLS typing style, `set_last_error`/`take_last_error`)
- `src/tag.rs` (tag model and `defunct` reload flag)
- `src/layout.rs` (filtering windows by focused tag intersection)
- `src/api.rs` (what the gRPC-to-calloop bridge costs in complexity)
