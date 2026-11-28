---
title: Scheduling and the target rate
sidebar_position: 4
description: How -R and --stages place every request in time, how precisely wperfk sends, and how it reports when the schedule was not met.
---

# Scheduling and the target rate

In rate mode, latency is only as good as the schedule it is measured against. This page explains how wperfk builds the schedule, how close to it the requests go out, and what it tells you when the schedule was not met.

## The schedule

Every request of the run has one place in one schedule. With `-c C` connections, connection *j*'s *k*-th request is the run's (*k·C + j*)-th:

- With `-R R`, the *n*-th request is due at `n / R` seconds after the run starts. Each connection sends `R / C` requests per second, and the connections take turns, so the server sees requests evenly spaced, `1 / R` apart, from the first one.
- With rate `--stages`, the rate changes along a curve of linear ramps and steps, and the *n*-th request is due at the moment the integral of the rate reaches *n*. So each stage gets exactly the number of requests its curve calls for, and the connections stay evenly spread at every rate.

All connections open at once when the run starts. `-c` is split over the threads as evenly as it divides: with `-t3 -c10`, the threads get 4, 3 and 3.

wrk2 gives each connection its own schedule, starting when the connection opens, and opens a thread's connections 5 ms apart so that their requests don't all coincide. That takes 5 ms per connection to reach the rate (5 seconds for 1000 connections on one thread), and the spacing between requests depends on those 5 ms rather than on the rate. wperfk used the same scheme until P26.

`-R` accepts a plain number of requests per second, an SI suffix (`5k`), or a count per period: `50/1s`, `3000/1m`, `5/100ms`. The rate must come to at least 1 req/s in total.

## How precisely requests go out

wperfk schedules sends to about **0.1 ms**:

- Linux 5.11 and later waits with `epoll_pwait2`, which takes a nanosecond timeout, and removes the thread's timer slack.
- macOS and FreeBSD use kqueue's nanosecond timeouts.
- Windows and older Linux kernels wait in whole milliseconds, then poll for the last 0.1 ms (on Windows, timer resolution is raised to 1 ms for the run). `WPERFK_NO_EPOLL_PWAIT2=1` forces this path on Linux, for testing.

Sends due within 0.1 ms of each other share one wakeup. wrk2 rounds its timers to whole milliseconds and adds half a millisecond, so every request it sends is up to a millisecond late, and it reports that lateness as latency: its floor on any server is about 1 ms. At 10,000 req/s against a fast local server, wrk2's corrected p50 is 1.04 ms and wperfk's 65 µs (see the [benchmarks](https://sumeetchhetri.github.io/wperfk/benchmarks)).

The price is CPU: evenly spaced sends mean about one wakeup per send, where wrk2 wakes once a millisecond and sends a burst. At 10k–20k req/s on one thread with 64 connections wperfk uses 1.3–1.5× the CPU per request of wrk2, and at 1000 req/s about 2× (still about 6% of one core). At 1000 connections it uses less than wrk2 and delivers the full rate (10k req/s, where wrk2 reaches 3.8k in a 4-second run), because its timers live in a heap where wrk2's are a list searched on every pass.

## How late the client was

A client falls behind its schedule for two reasons: the server made it wait (each connection has one request, or one `-p` batch, in flight, so a slow response delays the next send), or the client itself was slow (CPU, timers). [Coordinated omission correction](coordinated-omission.md) puts the first into the latency; the second is reported on its own:

- **Schedule lag** (`max schedule lag`, `schedule_lag_max_us`): the furthest any request was sent behind its due time.
- **Achieved** (`achieved`, `rate_achieved_pct`): completed requests as a share of the requests the schedule called for up to the end of the run.

Below 95% achieved, the report adds a warning and `rate_limited_by` names the cause:

| `rate_limited_by` | Meaning | What to do |
|---|---|---|
| `none` | 95% or more achieved | Nothing |
| `connections` | At the measured response time, `-c` connections with one request (or one `-p` batch) each in flight cannot carry the rate | Raise `-c` (the warning suggests a value), or use `-p` |
| `unknown` | The connections were enough; the server, or this client's CPU, could not keep up | If the client's CPU is saturated, add threads or machines; otherwise the server is the limit, and the latency shows what users would see |

`achieved>=95%` and `lag<10ms` work as [thresholds](../../reference/thresholds.md), so a CI job can refuse a result the client could not deliver.

## No calibration

Results cover the whole measured run: latency, counts, [interval lines](../../reference/interval-format.md), per-target and per-stage statistics all describe the same requests, so they add up. To leave a start-up period out (connection setup, a cold cache, a JIT), use `--warmup 30s`: it sends at the full rate and excludes that time from every result.

wrk2 instead restarts each thread's latency histograms about 10 seconds into a run ("calibration"), so its latency covers the run after the first 10 seconds while its counts cover all of it. wperfk did the same for plain `-R` until P26. To compare with wrk2 results, add `--warmup 10s`.

## Closed loop

A closed loop has no schedule: each connection sends its next request when the previous response arrives (or, with `-p`, when its whole batch has). There is no lag, no achieved %, and no correction. `--stages` with connection targets (`1m:200c`) opens and closes connections along the curve every 20 ms; a closing connection finishes the request it has in flight.
