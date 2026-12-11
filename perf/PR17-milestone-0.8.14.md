# PR17 — Presentation and protocol checks for tam-pane 0.8.14

- **Date** 2026-12-11
- **Builds** tam-pane 0.8.13 at `2c3b7e8` and the 0.8.14 Develop build in
  this commit, with identical libtam archives and default optimized flags.
  Reference libraries were wlroots 0.20.2 and Pixman 0.46.4.

## Headless presentation

Used `tests/bench-headless-present.py` and the
[PR16 workloads](PR16-backend-dispatch.md). Ran the baseline, candidate,
candidate, then baseline. Each run warmed up for 30 frames and measured
300 frames per workload on one 1280×720 headless output. All runs
completed all frames. Values show the range across the two runs of each
build. CPU per frame uses process ticks over 330 frames plus setup.

| Workload | 0.8.13 median / p95, ms | 0.8.14 median / p95, ms | 0.8.13 / 0.8.14 CPU per frame, ms |
| --- | ---: | ---: | ---: |
| SHM | 16.287–16.298 / 16.557–16.563 | 15.991–16.356 / 16.727–16.731 | 0.42 / 0.42 |
| Synchronized child | 16.274–16.284 / 16.514–16.566 | 15.794–16.350 / 16.611–16.739 | 0.42 / 0.39 |

The SHM p95 was about 0.17 ms higher in both candidate runs, with CPU
unchanged at process-tick resolution. The child CPU difference was one
tick per run. Both builds used the wlroots public display. The headless
backend paces these workloads with a timer. In 0.8.14 its deadline is
based on the outer loop's post-poll millisecond clock. PR16 saw a similar
p95 increase before the native scene-buffer changes. These runs measure
the dispatch transition and cannot establish native desktop frame parity.

## Isolated protocol and region comparisons

Ran `make bench-wire-surface bench-wire-seat bench-region`. Each wire
workload used 2,000 samples.

| Workload | Native / wlroots median server ns/op | Native / wlroots p95 batch µs |
| --- | ---: | ---: |
| SHM commits | 339.4 / 1057.9 | 32.04 / 58.79 |
| Synchronized child commits | 298.6 / 968.0 | 43.32 / 66.58 |
| Pointer motion | 120.8 / 290.8 | 19.30 / 24.98 |
| Pointer motion, buttons, and wheel | 287.1 / 916.4 | 93.79 / 91.09 |

Each region workload used 11 rounds of 150,000 operations.

| Workload | Native median [range], ns/op | Pixman median [range], ns/op |
| --- | ---: | ---: |
| Single-box damage union | 6.9 [6.9–7.0] | 27.1 [27.0–28.4] |
| Scene occlusion subtraction | 13.6 [13.5–15.1] | 28.0 [27.9–28.7] |
| Fragmented clip intersection | 476.3 [472.2–535.9] | 251.3 [247.6–294.3] |

The native wire handlers used less median server time across all four
workloads. The mixed-input batch p95 and fragmented intersection favored
the references. The wire comparison excludes scene-buffer copies, GPU
uploads, scene traversal, and scanout.
