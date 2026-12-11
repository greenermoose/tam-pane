# PR13 — Native input method round trip and key delivery

Measured on 2026-12-11 with tam-pane 0.8.12, wlroots 0.20.2, and
libwayland 1.26.0. Run `make bench-wire-ime` for the socket-pair
comparison. Ten rounds alternate the server order, with 32 warmups
and 200 measured samples per server and workload in each round.

Composition sends a surrounding-text update through the server to the
IME. The IME returns deletion, insertion, and preedit. Every sample
checks the application commit serial and inserted UTF-8 text. The
second workload sends one press and release through the keyboard grab
and checks the event count. Server CPU includes dispatch and flush.
End-to-end latency includes client dispatch.

| Workload | Server | Median server CPU | p95 latency |
| --- | --- | ---: | ---: |
| Composition | tam-pane | 7.51 µs | 18.59 µs |
| Composition | wlroots | 9.04 µs | 21.47 µs |
| Grabbed key pair | tam-pane | 2.07 µs | 5.76 µs |
| Grabbed key pair | wlroots | 2.27 µs | 6.23 µs |

Native composition used 17% less median server CPU in this run.
Grabbed key delivery had a smaller difference, with sub-microsecond
gaps on both measures. The workload measures protocol handling on a
single thread. It does not measure desktop frame time, rendering, or
latency through physical input hardware.
