# B50: Cursor opens as an empty window on 0.8.29

- **Status:** Fix available
- **Severity:** high
- **Affected versions:** 0.8.29
- **Fixed in:** 0.8.30
- **Reported:** 2026-12-12, by Fred ("Starting cursor from the Quick
  Launch menu just starts a blank window")

## What happens

Cursor starts, and its window shows only the border and the empty
window fill. Cursor itself runs normally: its logs show both workbench
windows loading. The compositor journal shows the window stuck at
`show: chrome (content deferred) ... app=cursor ... await=<serial>
buf=1038x906` and never reaching `content visible`.

Chromium opened normally on the same build because its first buffer
already matched the tile (2058x1138 on a 2032x1102 window), so it needed
no resize configure. A Chromium window that maps at a different size
than its tile hangs the same way.

## What should happen

The window shows its chrome first and then the app content at the tiled
size, as on 0.8.27 (Cursor at 08:01 on 2026-12-12: first buffer
1038x906, then `content visible` after the resize).

## Steps to reproduce

Start any client that maps at its own size and then draws and acks
configures only inside frame callbacks, as Chromium and Electron do. Cursor
does this on every start. `tests/smoke-xdg-client --paced` does the same
headless; on 0.8.29 it prints `paced starved: no frame callback after map,
configure 1264x704 never drawn`.

## Cause

On first show, tam-pane keeps the app content off the scene until the
client acks the size configure (B19 mitigations, 0.7.36 to 0.7.40).
Chromium and Electron ack and draw only in a frame callback. Since 0.7.40,
`tp_client_frame_done_pending` answers frame callbacks for such
content-pending windows, called from the monitor frame handler.

The 0.8.29 wlroots removal (`fe809b2`) wrapped both that call in
`src/monitor.c` and the function in `src/client.c` in
`#ifndef TP_NATIVE_PRODUCTION`. Until 0.8.28, `monitor.c` was not built
with that define, so the call ran. Its `wire_window` branch is the one
native windows use. Without it, `tp_native_frame_done` answers only
surfaces on an output's frame-waiter list, and a surface off the scene
never joins that list. The client waits for a frame, the compositor waits
for the ack, and the window stays empty.

The paced-client check in `tests/test_input_headless.c` covers this only
on the legacy fixture, and the test binary builds `monitor.c` without
`TP_NATIVE_PRODUCTION`, so no fixture test could see the gap.

## Fix and verification

`tp_client_frame_done_pending` is built in production again. Only its
wlroots branch stays under `#ifndef TP_NATIVE_PRODUCTION`, and
`on_frame` calls it next to `tp_native_frame_done`. The two do not
overlap: one answers visible surfaces, the other only content-pending
windows.

`tests/smoke-headless.sh` check `paced` runs the production
`build/tam-pane` with `smoke-xdg-client --paced`. It failed on 0.8.29
(`chrome (content deferred)` and the starved message) and passes on
0.8.30, along with the rest of `make test`. Fred's check of Cursor on the
installed 0.8.30 is pending.
