---
title: Reading the report
sidebar_position: 3
description: What every line of wperfk's text report means, which numbers to trust for what, and the warnings it can print.
---

# Reading the report

wperfk's text report keeps wrk's layout, so wrk users can read it at a glance, and adds lines for what wrk could not tell you. This page goes through it top to bottom. The same numbers are in [`--json`](../reference/json-output.md), with the field names given here.

## Header

```text
Running 10s test @ http://127.0.0.1:8080/
  2 threads and 64 connections
  Mode: constant rate 10000 req/s (latency corrected for coordinated omission)
```

- **Running … @ URL**: the duration and the URL. With `--targets`, the URL is the first target's (or the one you gave).
- **threads and connections**: `-t` and `-c`. Connections are spread evenly over the threads.
- **Mode** says which [load model](concepts/load-models.md) ran, and whether latency is corrected:
  - `closed loop, max throughput (latency NOT corrected for coordinated omission)`: no `-R`.
  - `constant rate N req/s (latency corrected for coordinated omission)`: `-R N`.
  - `N stages, open loop (…), up to N req/s` or `N stages, closed loop, up to N connections`: `--stages`.

  Never compare closed-loop latency with rate-mode latency: they measure different things ([why](concepts/coordinated-omission.md)).
- With `--targets` on several origins, a line lists them with their connections (`3 origins: http://a:80 (2 conns), …`).
- With `--warmup`, a line says how long the warm-up was; nothing from it is in the results.
- In a plain `-R` run longer than 10 s, each thread prints `Thread calibration: mean lat.: 0.071ms, rate sampling interval: 10ms` about 10 s in. That is wrk2's calibration: the thread's latency histograms restart at that point, so the latency reported covers the run after it, while request counts cover the whole run. `--stages` runs never calibrate ([why it matters](concepts/scheduling.md#calibration)).

## Thread stats

```text
  Thread Stats   Avg      Stdev     Max   +/- Stdev
    Latency    71.62us  159.57us   9.62ms   98.94%
    Req/Sec     9.92k     0.00     9.92k     0.00%
```

- **Latency**: mean, standard deviation and maximum response time over all requests. `+/- Stdev` is the share of samples within one standard deviation of the mean: high means a tight distribution with few outliers. In rate mode this is the corrected latency.
- **Req/Sec**: requests per second per thread, sampled over the run. In rate mode it is flat by design (each thread sends its share of `-R`), so its stdev is 0.

The mean hides the tail. Use the percentiles for anything that matters.

## Latency distribution (`--latency`)

```text
  Latency Distribution (HdrHistogram - Recorded Latency)
 50.000%   55.00us
 75.000%   75.00us
 90.000%  102.00us
 99.000%  244.00us
 99.900%    2.87ms
 99.990%    5.41ms
 99.999%    6.33ms
100.000%    9.63ms
```

The percentiles come from an [HdrHistogram](concepts/histograms.md) with 3 significant digits: every value is exact to 0.1%. `99.000% 244us` means 99% of requests completed within 244 µs. `100.000%` is the maximum.

`--latency` then prints the **detailed percentile spectrum**: one line per step towards 100%, with the value (in ms), the percentile, the count of samples at or below it, and `1/(1-Percentile)`. This is HdrHistogram's standard output format: paste it into the [HdrHistogram plotter](https://hdrhistogram.github.io/HdrHistogram/plotFiles.html) to draw the latency curve. The `#[Mean …]` and `#[Max …]` lines close it.

`-U` adds the same table for the **uncorrected** latency (measured from when each request was actually sent). In rate mode, the gap between the two tables is the queueing the correction exposed.

## Volume and errors

```text
  99247 requests in 10.00s, 10.88MB read
  Socket errors: connect 0, read 2, write 0, timeout 5
  Non-2xx or 3xx responses: 12
  Unexpected responses (--expect-*): 3
  Status codes: 200=99232 503=12
```

- **requests**: completed responses (`requests` in JSON), the measured time, and the bytes read (`bytes`).
- **Socket errors** (only when there are any): `connect` (a connection could not be opened), `read` and `write` (a socket failed mid-request), `timeout` (a request in flight got no response within `--timeout`, default 2 s), and with HTTP/2 or HTTP/3, `reset` (the server reset a stream). A server closing an idle connection is not an error: it shows as a reconnect.
- **Non-2xx or 3xx responses**: responses with status 400 or above (`errors.status`).
- **Unexpected responses**: `--expect-status` or `--expect-body` failures (`errors.mismatch`); they make the exit code 3.
- **Status codes**: with `--status-codes`, the count per status code.

## Connections

```text
  Reconnects: 12 (server closed the connection, or --no-keepalive)
  Connect: 64 opened, mean 6.28us, p50 3.00us, p99 90.00us, max 110.00us
  TLS: 64 handshakes, mean 1.10ms, p50 1.02ms, p99 2.31ms, max 2.40ms
```

- **Reconnects** (when there are any): new connections that were not caused by an error. The server closed the connection (`Connection: close`, or its idle timeout while nothing was in flight), `--no-keepalive`, or an HTTP/2 or HTTP/3 `GOAWAY`.
- **Connect** and **TLS** (with `--latency` or `--no-keepalive`): TCP connect time and TLS handshake time, one sample per connection opened. With HTTP/3 both record the QUIC handshake.

## Throughput

```text
Requests/sec:   9924.58
Transfer/sec:      1.09MB
```

Completed responses and bytes read per second of measured time. In a closed loop, `Requests/sec` is the result. In rate mode it should match `-R`, and the next line checks that it did.

## Rate (rate mode and rate stages)

```text
Rate: target 10000 req/s, achieved 99.2%, max schedule lag 9.48ms
```

- **achieved**: completed requests as a share of the requests the schedule called for (`rate_achieved_pct`). It can read slightly under 100% because requests still in flight at the end don't count.
- **max schedule lag**: the furthest any request was sent behind its scheduled time (`schedule_lag_max_us`): how late the client ever was.

Below 95%, a warning names the likely cause (`rate_limited_by`):

```text
  warning: target rate not reached. At the measured response time (mean 12.40ms),
  64 connections can carry at most ~5161 req/s. Use -c 149 or more,
  unless the server is already saturated.
```

That one (`connections`) means each connection's one request in flight (or one `-p` batch) is the limit: raise `-c`. The other (`unknown`) means the server, or the client's own CPU, could not keep up; the latency then includes the time requests waited behind the schedule, which is the honest answer to "what would users see at this rate".

## Stages, targets, thresholds

With `--stages`, a table gives each stage's requests, achieved % and corrected latency:

```text
Stages:
   #  Duration  Rate (req/s)            Requests  Achieved       p50       p99
   1        5s  0 -> 5000                  12500    100.0%   52.00us  287.00us
   2       10s  5000 -> 5000               50000    100.0%   38.00us   97.00us
   3        0s  5000 -> 10000                  0         -         -         -
   4        5s  10000 -> 10000             50000    100.0%   54.00us  130.00us
   5        5s  10000 -> 0                 25000    100.0%   43.00us  192.00us
```

With `--targets` and `--latency`, a table gives each target's requests, errors and latency (the first 50 targets; all of them are in JSON):

```text
Targets (latency corrected):
     #  Method  URL                                           Requests    Errors       p50       p99       max
     1  GET     http://127.0.0.1:8080/users                       3324         0   65.00us  156.00us    2.26ms
     2  GET     http://127.0.0.1:8080/orders                      3323         0   67.00us  160.00us    0.87ms
     3  POST    http://127.0.0.1:8080/orders                      3322         0   70.00us  157.00us    2.27ms
```

With `--threshold`, the verdicts come last, and any failure makes the exit code 4:

```text
Thresholds: 2 passed, 1 failed
  FAIL  p99<100us                180us
  PASS  errors<0.1%              0.00%
  PASS  achieved>=95%            99.71%
```

## Live progress

`--progress 1s` prints a line to stderr every second while the run goes on, so it never mixes with `--json` on stdout:

```text
  [run     1.0s] 57572 requests, 57465 req/s, 0 errors
  [run     2.0s] 110288 requests, 52624 req/s, 0 errors
```

## What to trust for what

| Question | Number |
|---|---|
| How much can this server take? | Closed loop `Requests/sec`, at a connection count like production's |
| What latency do users see at N req/s? | Rate mode (`-R N`) percentiles, with `achieved` near 100% |
| Where does latency break? | A [ramp](../how-to/ramps-and-stages.md): the stage where p99 climbs or achieved drops |
| Is this release slower? | The same rate-mode test before and after, compared on p99 or p99.9 with a [threshold](../how-to/thresholds-in-ci.md) |
| Did the client hold the test back? | `achieved`, `max schedule lag`, `rate_limited_by` |
