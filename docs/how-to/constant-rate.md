---
title: Test latency at a constant rate
sidebar_position: 3
description: Measure the latency users see at a given request rate, corrected for coordinated omission, and check the rate was really delivered.
---

# Test latency at a constant rate

**Goal:** the latency users would see at a given traffic level.

```bash
wperfk -t4 -c200 -d2m -R 5000 --latency https://api.example.com/orders
```

1. **Choose the rate** from production: the peak you expect, or a multiple of it. `-R` takes requests per second, or a count per period: `300000/1m`, `50/1s`, `5/100ms`.
2. **Choose enough connections.** Each carries one request at a time, so you need at least `rate × response time`. At 5000 req/s and 20 ms that is 100; take twice that for slow moments. Too many costs only memory.
3. **Run long enough** to see the tail: p99.9 needs thousands of samples, and stalls such as garbage collection happen every few seconds or minutes. Two minutes is a reasonable minimum; ten is better for a release decision.
4. **Check the `Rate:` line first.** `achieved` should be close to 100%. If it is below 95%, the result describes a lower rate than you asked for, and the warning says why ([Scheduling](../guide/concepts/scheduling.md#how-late-the-client-was)).
5. **Read the percentiles you have SLOs for**, usually p99 and p99.9.

## Leave out the start-up

Results cover the whole run, from the first request. To leave a start-up period out (connection setup, a cold cache, a JIT warming up), add `--warmup`: traffic flows at the full rate during it, and nothing from it is in the results:

```bash
wperfk -t4 -c200 -d10m -R 5000 --warmup 30s --latency URL
```

wrk2 dropped the first 10 seconds of latency on its own ("calibration"); wperfk does not, so if you compare with wrk2 results, add `--warmup 10s`.

## Compare corrected and uncorrected latency

```bash
wperfk -t4 -c200 -d2m -R 5000 --latency -U URL
```

`-U` adds the latency measured from the actual send. Where the two tables agree, the server kept up. Where the corrected one is much higher, requests queued behind slow ones: that queueing is real user-facing latency that a closed loop would hide.

## In CI

Add thresholds, so the run fails the job when it misses its targets, and refuse results the client couldn't deliver:

```bash
wperfk -t4 -c200 -d2m -R 5000 --json \
       --threshold 'p99<250ms,p99.9<1s,errors<0.1%' --threshold 'achieved>=95%' URL > result.json
```

See [Thresholds in CI](thresholds-in-ci.md).
