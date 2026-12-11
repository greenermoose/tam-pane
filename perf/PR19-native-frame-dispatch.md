# PR19 — Headless presentation with native frame scheduling

2026-12-11. Compared 0.8.13 at `2c3b7e8` with the Develop build
containing native frame scheduling, buffer damage, and keyboard state.
Both builds used the same installed libtam archives and default
optimization flags. The [PR16 workloads](PR16-backend-dispatch.md) ran
in baseline, Develop, Develop, baseline order on one 1280×720 headless
output. Each workload completed 30 warm-up and 300 measured frames
without discard.

| Build and run | SHM median / p95 (ms) | SHM CPU (ms) | Synchronized child median / p95 (ms) | Child CPU (ms) |
| --- | --- | --- | --- | --- |
| 0.8.13 first | 16.357 / 16.638 | 160 | 16.325 / 16.637 | 160 |
| Develop first | 15.776 / 16.862 | 170 | 15.866 / 16.734 | 150 |
| Develop second | 15.887 / 16.789 | 150 | 15.891 / 16.824 | 160 |
| 0.8.13 second | 16.329 / 16.633 | 160 | 16.326 / 16.647 | 150 |

Mean compositor CPU was equal for both builds on each workload.
Mean median latency fell by 0.512 ms for SHM and 0.447 ms for the
synchronized child. Mean p95 increased by 0.190 ms and 0.137 ms
respectively, within the 1 ms budget. CPU includes client setup and
uses 10 ms process ticks.
