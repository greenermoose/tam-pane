# PR04 — Native Wayland buffer and surface protocol cost

- **Date** 2026-12-10
- **Builds** tam-pane 0.8.3, built with `-O2`, and installed wlroots 0.20.2
- **Method** `make bench-wire-surface` on the same host and process,
  with libwayland 1.26.0 and identical SHM clients over socket pairs

Each engine ran ten rounds with 32 warm-up batches and 200 timed batches
per round. Run order alternated. Both servers retained the current buffer
until replacement. The harness checked that every older buffer was released
by the end of each batch and that detach released the last buffer. A steady
batch contains 32 surface updates. A synchronized batch also contains eight
parent commits, each following four child updates.

| Workload | Engine | Batches | Median server CPU per commit | p95 batch latency |
| --- | --- | ---: | ---: | ---: |
| Steady SHM | wlroots | 2,000 | 1071.4 ns | 65.28 µs |
| Steady SHM | tam-pane | 2,000 | 309.0 ns | 35.01 µs |
| Synchronized child | wlroots | 2,000 | 986.6 ns | 72.41 µs |
| Synchronized child | tam-pane | 2,000 | 276.0 ns | 37.16 µs |

Median server CPU per commit fell 71% for steady SHM and 72% for
synchronized children. Batch latency includes client request construction
and the sync round trip. Server CPU covers dispatch and flush. The benchmark
exercises protocol dispatch, state application, and buffer release with
one client, sealed SHM and a single damage rectangle. It does not draw,
upload pixels, wait for a display, or exercise GPU import. Desktop
measurements remain part of the compositor cutover.
