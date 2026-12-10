# PR08 — Native clipboard replacement and transfer cost

- **Date** 2026-12-10
- **Builds** tam-pane 0.8.7 with `-O2`, wlroots 0.20.2, libwayland 1.26.0
- **Reproduce** `make bench-wire-data`

The same libwayland client binds the core v3 data manager against each
server. It uses a serial from a real pointer button event and replaces the
selection with a new single-MIME source. The focused client has one or
32 data devices. It waits for the offers, requests the MIME through a pipe
descriptor, and verifies the byte delivered by the source.

Ten rounds alternate the server order. Each round warms up with 32
replacements and times 200 per server and device count. Server CPU covers
processing and flushing the replacement. Offer latency ends at client
dispatch, and transfer latency includes the follow-up request and pipe byte.

| Devices | Server | Median server CPU | p95 offer latency | p95 transfer latency |
| ---: | --- | ---: | ---: | ---: |
| 1 | wlroots | 4.77 µs | 13.95 µs | 31.90 µs |
| 1 | tam-pane | 3.39 µs | 9.25 µs | 24.15 µs |
| 32 | wlroots | 16.67 µs | 50.01 µs | 70.57 µs |
| 32 | tam-pane | 7.93 µs | 39.68 µs | 56.50 µs |

Median server CPU fell 29% with one device and 52% with 32. The p95
transfer fell 24% and 20%, respectively. This measures clipboard protocol
work on a socket pair. Desktop frame measurements follow the 0.8.14 cutover.
