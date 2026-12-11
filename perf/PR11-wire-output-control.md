# PR11 — Output-management publication

Run `make bench-wire-output-control` to compare the private native display
with wlroots 0.20.2 and libwayland 1.26.0 over Unix socket pairs. Each head
has one current custom mode. The change workload alternates the first
head's x position. Every listener must receive the same position and
`done` counts in both implementations. The no-change workload must
emit neither event.

Six rounds alternate server order. Each round discards 32 warmups and
retains 200 samples. Publication measures server-thread CPU through
snapshot comparison and event queuing. The next column includes a
nonblocking event-loop and flush pass. Client latency runs from the
start of publication through dispatch of the last listener. Times are
in µs. Paired values show tam-pane first and wlroots second.

| Workload | Heads | Listeners | Publication median | Server CPU median | Client p95 |
| --- | ---: | ---: | ---: | ---: | ---: |
| No change | 1 | 1 | 0.58 / 0.57 | 1.43 / 1.24 | 2.29 / 2.10 |
| Position | 1 | 1 | 0.75 / 0.92 | 2.58 / 2.56 | 6.04 / 5.83 |
| No change | 1 | 8 | 0.59 / 0.58 | 1.81 / 1.27 | 4.69 / 4.13 |
| Position | 1 | 8 | 1.29 / 2.40 | 10.06 / 10.26 | 34.72 / 33.84 |
| No change | 3 | 1 | 0.66 / 0.62 | 1.50 / 1.28 | 2.36 / 2.13 |
| Position | 3 | 1 | 0.83 / 0.97 | 2.67 / 2.62 | 6.12 / 6.12 |
| No change | 3 | 8 | 0.67 / 0.63 | 1.90 / 1.32 | 4.78 / 4.18 |
| Position | 3 | 8 | 1.40 / 2.46 | 10.12 / 10.25 | 33.63 / 34.85 |

At eight listeners, position publication used 43–46% less CPU and
total server CPU fell 1–2%. No-change samples with the loop pass were
slower, and p95 client latency for changes varied in both directions.
This benchmark covers output-control traffic. Rendering, presentation,
and hardware transactions are measured during live integration.
