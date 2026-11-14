---
title: Load models
sidebar_position: 2
description: Closed loop (max throughput, wrk) and open loop (constant rate, wrk2), what each measures, and which to use.
---

# Load models

wperfk generates load in one of two ways. Which one runs is decided by one option: `-R` (or a rate `--stages` plan) means open loop; without it, closed loop. The report's `Mode:` line and the JSON `mode` field (`closed` or `rate`) always say which.

## Closed loop: as fast as the server answers

```bash
wperfk -t4 -c100 -d30s URL
```

Each of the `-c` connections sends a request, waits for the response, and sends the next at once. The client never sends faster than the server answers: when the server slows down, the load slows down with it. This is wrk's model.

What it measures well: **throughput**, the most requests per second the server completes with that many requests in flight. Use it for capacity ("how many req/s at 100 concurrent requests?") and for comparing two builds of a server on the same machine.

What it measures badly: **latency**. When the server stalls for one second, a closed loop simply waits, so it records one slow request per connection instead of the second's worth of requests real users would have sent and seen delayed. That is [coordinated omission](coordinated-omission.md). Closed-loop latency is therefore never corrected, and the report says so.

Knobs that matter: `-c` sets the concurrency, the main input of the result. `-p N` pipelines N requests per connection (HTTP/1.1) or keeps N streams in flight (HTTP/2, HTTP/3). `-t` should match the client cores you can spare: more threads than cores just adds contention.

## Open loop: a constant rate

```bash
wperfk -t4 -c100 -d30s -R 2000 URL
```

Requests are sent on a schedule, 2000 per second in total, spread evenly over the connections, whatever the server does. When the server stalls, the schedule keeps going: the requests that should have been sent during the stall are sent late, and wperfk measures each one from when it was **due**, not from when it went out. This is wrk2's model.

What it measures well: **latency at a given load**, the latency users would see at 2000 req/s, stalls included. Use it for latency SLOs, regression tests and finding the rate where latency breaks.

What to watch: the client must be able to keep the schedule. Each connection has one request in flight (or one `-p` batch), so it can carry at most `1 / response time` req/s. With too few connections the rate is not reached, and the report's `Rate:` line and `rate_limited_by` say so. See [Scheduling and the target rate](scheduling.md).

## Ramps and steps

`--stages` runs a sequence of stages in one continuous run, each a linear ramp from the previous target to its own:

```bash
wperfk -t4 -c200 --stages 30s:1000,2m:1000,0s:5000,1m:5000,30s:0 URL     # rate: open loop
wperfk -t4 --stages 30s:50c,2m:200c,30s:0c URL                            # connections: closed loop
```

Rate targets make the run open loop; targets with a `c` suffix are connection counts, so the run is a closed loop whose connections open and close along the ramp. [Ramps and stages](../../how-to/ramps-and-stages.md) shows how to use them.

## Which to use

| You want to know | Use |
|---|---|
| The latency users see at N req/s | Open loop: `-R N` |
| Whether a change made latency worse | Open loop, same `-R` before and after, compared on p99 or p99.9 |
| The rate where latency breaks (the knee) | Open loop with rising `--stages` |
| Peak throughput at a concurrency | Closed loop: `-c N` |
| Behaviour as users log in over time | Closed loop with `c` `--stages` |
| A quick smoke check that a server answers | Closed loop, a few seconds |

When in doubt, use a rate. A closed loop is a good tool for one question, peak throughput, and a misleading one for every latency question.
