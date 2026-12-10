# PR07 — Native layer-shell configure and acknowledgment cost

- **Date** 2026-12-10
- **Builds** tam-pane 0.8.6 with `-O2`, wlroots 0.20.2, libwayland 1.26.0
- **Reproduce** `make bench-wire-layer` with the same builds

The same layer-shell v4 client uses one socket pair per server. One
or 32 mapped SHM panels at the output origin alternate between 32 and
40 logical pixels of requested width. The client reuses its buffers,
acknowledges each configure, and commits. The fixture checks configure
counts and dimensions, mapped geometry on the native side, and
committed serials on both servers. The reference host implements the
equivalent fixed-size, zero-margin, zero-zone placement for this
workload and calls wlroots' layer configure helper.

Each workload alternates server order over ten rounds, with 32 warm-up
batches and 200 timed batches per round. Server CPU includes placement,
configure emission and flushing, and processing acknowledgments and
commits. Batch latency includes client dispatch and request submission.

| Panels per batch | Server | Median server CPU per configure | p95 batch latency |
| ---: | --- | ---: | ---: |
| 1 | wlroots | 6,863.0 ns | 13.93 µs |
| 1 | tam-pane | 5,240.0 ns | 11.95 µs |
| 32 | wlroots | 1,279.6 ns | 70.86 µs |
| 32 | tam-pane | 458.3 ns | 43.12 µs |

Median server CPU fell 24% for one panel and 64% for 32 panels.
Batch p95 fell 14% and 39%, respectively. These figures cover the
socket workload. The 0.8.14 desktop cutover enables measurement of
compositor frame timings with real clients and outputs.
