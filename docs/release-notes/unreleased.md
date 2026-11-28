---
title: Next release (unreleased)
sidebar_position: 1
description: What is on main since 0.1-alpha - the second roadmap, P12 to P26.
---

# Next release (unreleased)

Everything on `main` since [0.1-alpha](0.1-alpha.md): the second roadmap, which closes the gaps found by comparing wperfk with k6, oha, vegeta and others ([comparison](../COMPARISON.md)). Output formats only gained fields; existing options, scripts and `--json` readers keep working.

## Load and measurement

- **Thresholds** (P12): `--threshold 'p99<250ms,errors<0.1%'`, repeatable, on runs and on `wperfk merge`; exit code 4 on failure.
- **Target rate diagnosis** (P12): a `Rate:` line with achieved %, max schedule lag and the likely cause; `rate_achieved_pct`, `schedule_lag_max_us` and `rate_limited_by` in `--json`.
- **Microsecond send scheduling** (P16): `-R` sends to about 0.1 ms (`epoll_pwait2`, kqueue), and corrected latency counts only server-caused delay. At 10k req/s, corrected p50 went from 1.03 ms (as in wrk2) to under 0.1 ms.
- **Stages** (P18): `--stages` for rate and connection ramps and steps in one run, with exact per-stage schedules and statistics.
- **Interval output** (P19): `--interval-out`, one JSON line per interval with exact sparse histograms; `wperfk merge --intervals`.

## Requests and protocols

- **Pipelining for every request source** (P17): `-p` with Lua `request()` and `--targets`.
- **Per-target statistics** (P20): requests, errors and latency per target in `--json` and `--latency`; targets are served from C.
- **Several origins** (P21): targets on any number of origins, http and https mixed; `--resolve` per host.
- **HTTP/2** (P22): `--http2` (TLS, ALPN) and `--h2c`, with `-p` concurrent streams, per-stream correction, `errors.reset`.
- **HTTP/3** (P23): `--http3` over QUIC (ngtcp2, nghttp3, OpenSSL 3.5), in every release binary except FreeBSD's.

## Connections

- **Connection lifecycle** (P14): a server closing an idle connection is a reconnect, not a read error; timeouts count only requests in flight; `--no-keepalive`; connect and TLS timing; `--source-ip`. Fixes for silently uncounted refused connects and stale state after reconnects.

## Performance

- **Benchmark harness and CI gate** (P15): `bench/bench.py` against wrk, wrk2, oha, vegeta, bombardier and k6; closed-loop connections open directly, removing a server-idle gap from 1000 connections.
- **Performance pass** (P24): no `epoll_ctl` calls per request (wrk and wrk2 made up to 4), a timer heap in place of wrk's list (−29% rate-mode CPU at 1000 connections), and `--busy-poll` for same-host benchmarks.

## Quality

- **Tests** (P13): a stalling server that proves the CO correction, unit tests (`make check`), libFuzzer targets for every input parser in CI.

## Scheduling (P26)

- **Plain `-R` uses the run-wide schedule** that `--stages` uses: requests are evenly spaced from the first one, and all connections open at once. wrk2's 5 ms connection stagger is gone, so many connections reach the rate immediately (1000 connections on one thread took 5 s before).
- **No calibration**: wrk2's histogram reset 10 s into a plain `-R` run is gone. Latency, counts and interval lines cover the same requests. Use `--warmup` to exclude a start-up.
- **Every connection opens**: a `-c` that is not a multiple of `-t` used to drop the remainder (as wrk and wrk2 do); it is now spread over the threads.

## Documentation

- **Website** (P25): this site, with guides, concepts, how-tos and a full reference, built from `docs/`.

## Upgrade notes

- `--json` and interval readers: new keys were added (`protocol`, `stages`, `targets`, `origins`, `errors.reset`, connection fields). Ignore keys you don't know.
- `--hist-out` files from 0.1-alpha merge with new ones.
- A server's idle close no longer counts as a read error, so error counts against such servers drop.
- Rate-mode latency on fast servers is lower than 0.1-alpha's (and wrk2's): the client's timer granularity is no longer counted.
- Plain `-R` latency now includes the first 10 s of a run; add `--warmup 10s` to compare with 0.1-alpha or wrk2 results. Rate-mode client CPU is higher at low rates (evenly spaced sends wake the client once per request).
- `-c` not a multiple of `-t` now opens all `-c` connections.
