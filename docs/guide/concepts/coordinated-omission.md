---
title: Coordinated omission
sidebar_position: 3
description: Why closed-loop latency hides stalls, how wperfk corrects rate-mode latency, and how it keeps its own lateness out of the result.
---

# Coordinated omission

Coordinated omission is the name Gil Tene gave to a measurement error most load tools make: the tool waits for a slow server, so it stops sending the requests that would have been slow, and those requests are never measured. The client "coordinates" with the server to omit the bad samples.

## The problem, with numbers

A server answers every request in 1 ms, except for one 1-second stall. A closed-loop client with one connection sends a request every 1 ms. During the stall it sends one request, waits a second, and records one 1-second sample. Over a 100-second test that is 99,001 samples, one of them slow: the p99, p99.9 and even p99.99 all say 1 ms.

Users don't wait for each other. At 1000 req/s, about 1000 users arrived during that second, and on average each waited half a second. The real p99.9 is hundreds of milliseconds; the closed-loop report says 1 ms. It is not a little wrong, it is wrong by orders of magnitude, and in the tail where SLOs live.

## The correction

In rate mode (`-R` or rate `--stages`) every request has a scheduled send time. wperfk records each response's latency from that time when the server made the request late:

- The request was due while its connection was still waiting for the previous response (or was still connecting): the server caused the delay. **Latency starts at the scheduled time.** The stalled second above becomes a second's worth of slow samples, as users would see it.
- The connection was free when the request was due: the server did not cause any delay. **Latency starts at the actual send.**

The second rule matters as much as the first. A client sends a request late for reasons of its own too: its timer woke up a little late, or its CPU was busy. wrk2 counts that as server latency, which is why it reports a floor of about 1 ms on any server (its timers round to whole milliseconds). wperfk keeps its own lateness out of the latency and reports it separately, as the [schedule lag](scheduling.md#how-late-the-client-was).

The corrected histogram is the one in the report, `--json`'s `latency`, thresholds and `--hist-out`. The **uncorrected** latency, measured from the actual send, is kept too: `-U` prints it, and `--json` has it as `latency_uncorrected`. The gap between the two is the queueing the correction exposed.

## See it yourself

wperfk's test suite has a server that stalls, and asserts the effect. You can reproduce it with any server you can pause:

```bash
wperfk -t1 -c10 -d30s -R 1000 -U --latency URL    # pause the server for 1 s during the run
```

The corrected p99 is close to a second; the uncorrected p99 stays near the normal response time. A closed-loop run of the same server reports neither.

## Where correction does not apply

- **Closed loop** has no schedule, so there is nothing to correct against. Its `latency` and `latency_uncorrected` are identical, and the report header says the latency is not corrected. Use a rate for latency questions ([Load models](load-models.md)).
- **Pipelining** (`-p`) and **HTTP/2 or HTTP/3 streams** are corrected per request (or per stream): a request starts at its schedule when all of its connection's slots were busy then. With `-B`, latency is measured per pipelined batch instead of per request.

## Further reading

- Gil Tene, [How NOT to Measure Latency](https://www.youtube.com/watch?v=lJ8ydIuPFeU), the talk that named the problem.
- The [wrk2 README](https://github.com/giltene/wrk2), which describes the original correction.
