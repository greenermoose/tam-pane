# PR20 — Headless presentation after native adapter retirement

2026-12-11. Compared 0.8.13 at `2c3b7e8` with the Develop build that
retires production fixture protocol managers, begins and submits EGL
passes on the native path, and paints wire surfaces with `tp_region`.
Both builds used the same installed libtam archives and default
optimization flags. The [PR16 workloads](PR16-backend-dispatch.md) ran
in baseline, Develop, Develop, baseline order on one 1280×720 headless
output. Each workload completed 30 warm-up and 300 measured frames
without discard.

| Build and run | SHM median / p95 (ms) | SHM CPU (ms) | Synchronized child median / p95 (ms) | Child CPU (ms) |
| --- | --- | --- | --- | --- |
| 0.8.13 first | 16.409 / 16.763 | 170 | 16.389 / 16.720 | 170 |
| Develop first | 15.939 / 16.868 | 160 | 15.931 / 16.873 | 150 |
| Develop second | 15.978 / 16.896 | 160 | 15.918 / 16.822 | 150 |
| 0.8.13 second | 16.379 / 16.724 | 160 | 16.397 / 16.728 | 170 |

Mean median latency fell by 0.435 ms for SHM and 0.468 ms for the
synchronized child. Mean p95 increased by 0.138 ms and 0.124 ms
respectively, within the 1 ms budget. CPU uses 10 ms process ticks and
includes client setup.
