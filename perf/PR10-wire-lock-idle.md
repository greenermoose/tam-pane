# PR10 — Idle notification activity cost

Run `make bench-wire-lock-idle` for the socket-pair comparison with
wlroots 0.20.2 and libwayland 1.26.0. The benchmark alternates server order
over ten rounds, each with 32 warmups and 200 timed activity reports.
It verifies each subscription's event counts after every report.

Pending subscriptions have 60-second deadlines. Zero-timeout
subscriptions dispatch `resumed` and `idled` on each activity report.
Server CPU includes activity handling and server dispatch. Client
latency includes client dispatch or the check for pending bytes.

| Workload | Subscriptions | Server | Median CPU | p95 client latency |
| --- | ---: | --- | ---: | ---: |
| Pending | 1 | tam-pane | 0.86 µs | 1.68 µs |
| Pending | 1 | wlroots | 1.21 µs | 2.06 µs |
| Pending | 32 | tam-pane | 0.86 µs | 1.69 µs |
| Pending | 32 | wlroots | 1.93 µs | 2.79 µs |
| Events | 1 | tam-pane | 1.96 µs | 5.26 µs |
| Events | 1 | wlroots | 1.86 µs | 5.00 µs |
| Events | 32 | tam-pane | 3.47 µs | 17.02 µs |
| Events | 32 | wlroots | 6.31 µs | 20.11 µs |

At 32 subscriptions, median CPU fell 55% for pending notices and 45%
when sending events. With one event-producing subscription, the median
CPU difference changed direction across runs. Desktop frame measurements
follow the native cutover.
