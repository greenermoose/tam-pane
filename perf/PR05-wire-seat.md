# PR05 — Native Wayland pointer protocol cost

- **Date** 2026-12-10
- **Builds** tam-pane 0.8.4 built with `-O2`, installed wlroots 0.20.2,
  and libwayland 1.26.0
- **Method** `make bench-wire-seat` on the same host and process,
  with the same v9 pointer client connected over socket pairs

Each engine ran ten rounds with 32 warm-up batches and 200 timed batches
per round. Run order alternated. A batch contains 32 input samples with
one pointer frame each. The mixed workload adds a button transition and
one quarter detent of wheel motion to each sample. The harness checks
event counts and hashes the ordered event types and payloads while
allowing compositor-specific serial numbers.

| Workload | Engine | Batches | Median server CPU per sample | p95 batch latency |
| --- | --- | ---: | ---: | ---: |
| Motion | wlroots | 2,000 | 289.3 ns | 25.51 µs |
| Motion | tam-pane | 2,000 | 118.0 ns | 19.86 µs |
| Motion, buttons, wheel | wlroots | 2,000 | 921.1 ns | 91.77 µs |
| Motion, buttons, wheel | tam-pane | 2,000 | 258.0 ns | 70.18 µs |

Median server CPU fell 59% for motion and 72% for the mixed workload.
Batch p95 fell 22% and 24%, respectively. Server CPU includes event
emission, a nonblocking loop dispatch, and flushing. Batch latency also
includes client receipt and event dispatch. The native API takes fixed
coordinates and the wlroots API converts doubles during emission.
Samples use one focused client and a synthetic input stream. They
cover pointer protocol work. Measure frame latency, compositor CPU,
and missed frames on the desktop after cutover.
