---
title: Ramps and stages
sidebar_position: 4
description: Ramp the rate or the connections up and down in one continuous run, find the knee of the latency curve, and read per-stage results.
---

# Ramps and stages

`--stages` runs a load shape in one continuous run: no gap between stages, no schedule reset, and one set of results with a breakdown per stage.

## The syntax

```text
--stages DURATION:TARGET[,DURATION:TARGET]...
```

Each stage ramps linearly from the previous stage's target (0 before the first) to its own over its duration. A `0s` stage is an instant step. Targets are requests per second; with a `c` suffix they are connections. All stages of a plan use the same unit. `--stages` replaces `-R` and `-d`, and cannot be combined with `--warmup` (add a first stage instead). Targets accept SI suffixes (`5k`).

| Shape | Plan |
|---|---|
| Ramp up, hold, ramp down | `30s:1000,5m:1000,30s:0` |
| Start at a rate (step), hold | `0s:2000,10m:2000` |
| Steps | `0s:1000,1m:1000,0s:2000,1m:2000,0s:3000,1m:3000` |
| Spike | `0s:500,2m:500,0s:5000,30s:5000,0s:500,2m:500` |
| Slow ramp to find the knee | `10m:20k` |
| Users arriving, closed loop | `1m:50c,5m:200c,1m:0c` |

## Rate stages (open loop)

```bash
wperfk -t4 -c400 --stages 0s:1000,1m:1000,0s:2000,1m:2000,0s:4000,1m:4000,0s:8000,1m:8000 --latency URL
```

Every request has an exact place on the curve: connection *j*'s *k*-th request is the run's (*k·C + j*)-th, due where the integral of the rate reaches it. So each stage gets exactly the requests its curve calls for, and latency is corrected for coordinated omission throughout. `-c` (default 10) must carry the *highest* rate: choose it for the peak.

The report adds a table, and `--json` a `stages` array, with each stage's duration, from and to targets, requests, achieved % and corrected latency:

```text
Stages:
   #  Duration  Rate (req/s)            Requests  Achieved       p50       p99
   1        5s  0 -> 5000                  12500    100.0%   52.00us  287.00us
   2       10s  5000 -> 5000               50000    100.0%   38.00us   97.00us
   3        0s  5000 -> 10000                  0         -         -         -
   4        5s  10000 -> 10000             50000    100.0%   54.00us  130.00us
   5        5s  10000 -> 0                 25000    100.0%   43.00us  192.00us
```

A response belongs to the stage in which it completed. `0s` steps have no requests of their own.

## Find the knee

The knee is the rate where latency starts to climb steeply: the server is saturating, and queues build. Steps make it easy to read: hold each rate long enough for the tail to settle (a minute or more), and look for the first stage where p99 jumps or `achieved` drops below 100%.

```bash
wperfk -t4 -c1000 --stages 0s:2k,1m:2k,0s:4k,1m:4k,0s:6k,1m:6k,0s:8k,1m:8k,0s:10k,1m:10k \
       --interval-out knee.jsonl --json URL > knee.json
```

`--interval-out` adds a line per second, with the stage index, so you can plot latency over time and see the transition inside a stage ([Interval output](interval-output.md)).

## Connection stages (closed loop)

```bash
wperfk -t4 --stages 1m:50c,5m:200c,1m:0c URL
```

Connections open and close along the curve, adjusted every 20 ms, interleaved across threads. A closing connection finishes the request it has in flight. The plan's highest target sets the number of connections; `-c` is ignored. Use this to see throughput and (uncorrected) latency as concurrency grows; for latency at a rate, use rate stages.

## Thresholds and stages

`--threshold` applies to the whole run. `achieved` and `rate_limited_by` use the requests the curve scheduled. To gate on a single stage, read its entry in `stages` from `--json`.

Per-stage statistics are not carried through `--hist-out` and `merge`; the totals are.
