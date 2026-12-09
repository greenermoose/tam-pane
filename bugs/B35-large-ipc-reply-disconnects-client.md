# B35: A large IPC reply disconnects the client with no answer

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.2.3–0.7.46
- **Fixed in:** 0.7.47
- **Reported:** 2026-12-09, by Claude Code (Opus 5.5)
- **Found by:** R3

## What happens

When a reply (for example `windows` with many windows, or a few windows
with very long titles) is larger than the 64 KiB output cap, the IPC
client is disconnected with no reply. tam-dock then loses its window
list.

## What should happen

Titles and app IDs are cut to a fixed length in replies, and a reply that
still cannot fit gets `ERR reply too large`.

## Cause

`handle_line()` in `src/ipc.c` treated a failed queue as a dead client,
and window titles were copied in full, at any length.

## Fix and verification

0.7.47 cuts titles and app IDs in replies to 512 bytes at a UTF-8
character boundary (`tp_ipc_escape_append_capped()`), and `queue_reply()`
answers `ERR reply too large` for a reply over the cap. A client that
stops reading is still dropped when its pending output reaches the cap.
`test_ipc` checks the cut and its UTF-8 boundary.
