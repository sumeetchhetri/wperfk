---
title: Benchmarks
description: wperfk next to wrk, wrk2 and oha on one machine against one server, with the method and how to rerun it.
---

# Benchmarks

wperfk runs next to the tools it replaces or competes with, against the same server, on the same machine, one after the other. The table shows only what was measured. The numbers are indicative: they come from a small shared VM, and the method below lets you rerun them on your own hardware.

## Method

The bench is `bench/bench.py` in the wperfk repository. It builds a small Go server (`bench/server`, one core), pins the server and the client to different CPUs with `taskset`, and runs every tool through the same scenarios:

| Scenario | What each tool does | Why |
|---|---|---|
| closed, 64 conns | As many requests as the server answers, 64 connections, one thread per client CPU | Maximum throughput, and client CPU per request |
| closed, 2000 conns | The same with 2000 connections | Cost of many connections (memory, scheduling) |
| 10k req/s, 64 conns | A constant 10,000 req/s | Client CPU at a fixed rate, and the latency floor the tool adds |
| 1k req/s, 10 conns | A constant 1,000 req/s | The latency floor at a low rate |

Each tool runs 3 times per scenario for 5 s; the table gives the median. Latency in the rate scenarios is CO-corrected for every tool (oha with `--latency-correction`, which is off by default). `wperfk-busy` is wperfk with `--busy-poll 20us` (see [same-host benchmarks](/docs/how-to/same-host-benchmarks)).

On this VM, a tool's closed-loop req/s varies about ±20% from run to run, while CPU per request stays within ±5%: compare CPU per request first.

## Results

**2-vCPU VM, indicative.** Server (Go, 1 core) on CPU 0, client on CPU 1. November 2026: closed-loop rows with wperfk after P24, rate rows after P26.

| Scenario | Tool | Req/s | Client CPU µs/req | Peak RSS | p50 | p99 |
|---|---|---|---|---|---|---|
| closed, 64 conns | wperfk | 52,148 | 8.26 | 18 MB | 1.15 ms | 3.40 ms |
| | wperfk-busy | 72,029 | 12.72 | 18 MB | 829 µs | 2.46 ms |
| | wrk | 45,951 | 9.94 | 18 MB | 1.38 ms | 3.61 ms |
| | oha | 60,070 | 13.56 | 110 MB | 772 µs | 4.44 ms |
| closed, 2000 conns | wperfk | 40,532 | 10.09 | 18 MB | 46.4 ms | 66.6 ms |
| | wperfk-busy | 47,882 | 17.48 | 18 MB | 41.0 ms | 68.0 ms |
| | wrk | 38,111 | 11.59 | 18 MB | 47.2 ms | 84.8 ms |
| | oha | 44,582 | 17.61 | 163 MB | 41.7 ms | 82.4 ms |
| 10k req/s, 64 conns | wperfk | 10,000 | 27.16 | 18 MB | 47 µs | 261 µs |
| | wrk2 | 9,687 | 20.41 | 18 MB | 980 µs | 2.24 ms |
| | oha | 9,994 | 23.04 | 23 MB | 166 µs | 859 µs |
| 1k req/s, 10 conns | wperfk | 1,000 | 59.15 | 18 MB | 94 µs | 295 µs |
| | wrk2 | 996 | 29.29 | 18 MB | 930 µs | 1.92 ms |
| | oha | 1,000 | 79.03 | 18 MB | 113 µs | 329 µs |

What they show:

- **Closed loop:** wperfk uses the least client CPU per request and the same memory as wrk. On one host, a client that sleeps between responses makes the server pay for waking it, so a busier client gets more req/s from the same server; `--busy-poll` removes that cost and gives the highest req/s of all.
- **Rate mode:** wperfk delivers exactly the rate with the lowest corrected latency of the three. wrk2's ~1 ms floor is its own timer rounding. wperfk sends every request at its own time, evenly spaced, where wrk2 sends a burst once a millisecond: that costs client CPU (1.3× wrk2's at 10k req/s, 2× at 1k, about 6% of one core). At 1000 connections on one thread wperfk delivers 10k req/s, where wrk2 reaches 3.8k.
- vegeta, bombardier and k6 could not be built in this VM. The `bench` workflow (run it from the Actions tab) runs all of them on a GitHub runner.

The analysis behind these numbers, and what P24 changed, is in the [comparison](/docs/COMPARISON#measurements).

## Run it yourself

```bash
bench/bench.py --tools wperfk=./wperfk,wperfk-busy=./wperfk,wrk=/path/wrk,wrk2=/path/wrk2,oha=/path/oha \
               --repeat 3 --duration 5 --rate 10000 --out results
```

Needs Go (for the server) and the tools you name; missing ones are skipped. `--gate` runs the CI regression gate instead: wperfk's req/s and CPU per request against wrk, and its rate-mode CPU against wrk2.
