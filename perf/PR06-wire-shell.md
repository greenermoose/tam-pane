# PR06 — Native Wayland configure and acknowledgment cost

- **Date** 2026-12-10
- **Builds** tam-pane 0.8.5 with `-O2`, wlroots 0.20.2, libwayland 1.26.0
- **Reproduce** `make bench-wire-shell` with the same versions and build flags

Both servers use the same xdg-shell v5 client connected over a socket
pair, with one or 32 mapped SHM toplevels. Each batch changes size and
activation state once per window. The client acknowledges each
configure and commits the window. The harness checks the ordered role
and surface configure events, their payloads, and the committed state.
Serial values are checked against the corresponding server's state.

Each workload alternates server order over ten rounds, with 32 warm-up
batches and 200 measured batches per round. Server CPU includes
configure scheduling, event emission, flushing, and processing the
acknowledgment and commit. Batch latency also includes client dispatch
and request submission.

| Windows per batch | Server | Median server CPU per configure | p95 batch latency |
| ---: | --- | ---: | ---: |
| 1 | wlroots | 5,049.0 ns | 10.78 µs |
| 1 | tam-pane | 4,038.0 ns | 9.53 µs |
| 32 | wlroots | 939.5 ns | 58.00 µs |
| 32 | tam-pane | 327.8 ns | 35.16 µs |

Median server CPU fell 20% for one window and 65% for 32 windows.
Batch p95 fell 12% and 39%, respectively. The benchmark covers the
shell protocol path for mapped surfaces with a reused buffer.
Rendering, GPU synchronization, and frame latency are measured on
the desktop after cutover.
