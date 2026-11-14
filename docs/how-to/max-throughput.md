---
title: Measure maximum throughput
sidebar_position: 2
description: Find how many requests per second a server completes at a given concurrency, with a closed loop.
---

# Measure maximum throughput

**Goal:** the most requests per second the server completes with N requests in flight.

```bash
wperfk -t4 -c128 -d30s --latency https://api.example.com/health
```

1. **Pick `-c` to match the concurrency you care about**, such as the number of connections a load balancer keeps to each backend. Throughput depends on it: too few connections leave the server idle between requests, too many only add queueing.
2. **Pick `-t` for the client's spare cores.** Keep the client's CPU below about 80%; past that, you are measuring the client. Watch it with `top` during the run.
3. **Run long enough** for the server to warm up: 30 s or more, or add `--warmup 10s` to leave the warm-up out of the results.
4. **Read `Requests/sec`.** The latency of a closed loop is not what users see at that throughput ([why](../guide/concepts/coordinated-omission.md)); for that, run the rate you found with `-R`.

## Find the best concurrency

Throughput rises with connections until the server saturates, then flattens while latency keeps rising. A connection ramp shows the curve in one run:

```bash
wperfk -t4 --stages 0s:16c,30s:16c,0s:32c,30s:32c,0s:64c,30s:64c,0s:128c,30s:128c,0s:256c,30s:256c --interval-out conc.jsonl URL
```

Each 30-second stage holds a connection count; `--interval-out` gives requests per second over time, so you can read off where it stops growing.

## More throughput from the same client

- **Pipelining**: `-p 8` sends 8 requests per connection at once over HTTP/1.1 ([Pipelining](pipelining.md)). It measures the server under pipelined load, which most real clients don't produce: use it for capacity, not for realism.
- **HTTP/2 or HTTP/3 streams**: `--http2 -p 32` keeps 32 streams in flight per connection.
- **Same host as the server**: `--busy-poll 20us` stops the client's sleeps from costing the server CPU ([Same-host benchmarks](same-host-benchmarks.md)).
- **Several client machines**: [Distributed runs](distributed-runs.md).
