---
title: First run
sidebar_position: 3
description: A closed-loop throughput test, a constant-rate latency test, and the same results as JSON, step by step.
---

# First run

You need an HTTP endpoint you are allowed to load. The examples use `http://127.0.0.1:8080/`; any local server will do (`python3 -m http.server 8080` works, though it is slow).

> **Only load what you own.** A load test is indistinguishable from an attack to whoever runs the server. Test your own services, or ones you have permission to test.

## 1. How fast can it go? (closed loop)

```bash
wperfk -t2 -c64 -d5s http://127.0.0.1:8080/
```

`-t2` runs two threads, `-c64` keeps 64 connections open between them, and `-d5s` runs for five seconds. Each connection sends a request, waits for the response, and sends the next one at once:

```text
Running 5s test @ http://127.0.0.1:8080/
  2 threads and 64 connections
  Mode: closed loop, max throughput (latency NOT corrected for coordinated omission)
  Thread Stats   Avg      Stdev     Max   +/- Stdev
    Latency     1.26ms  748.36us  13.15ms   60.92%
    Req/Sec    25.52k     3.10k   39.71k    90.91%
  253069 requests in 5.00s, 27.75MB read
Requests/sec:  50612.90
Transfer/sec:      5.55MB
```

`Requests/sec` is the server's throughput with 64 requests in flight. The `Mode:` line warns that this latency is **not** what users would see at a given traffic level: in a closed loop, a slow response also delays the requests behind it, so the stall is never measured. For latency, use a rate.

## 2. What latency at a given traffic level? (constant rate)

```bash
wperfk -t2 -c64 -d10s -R 10000 --latency http://127.0.0.1:8080/
```

`-R 10000` sends 10,000 requests per second in total, on a schedule, whether or not the server keeps up. `--latency` adds the percentile table:

```text
Running 10s test @ http://127.0.0.1:8080/
  2 threads and 64 connections
  Mode: constant rate 10000 req/s (latency corrected for coordinated omission)
  Thread Stats   Avg      Stdev     Max   +/- Stdev
    Latency    71.62us  159.57us   9.62ms   98.94%
    Req/Sec     9.92k     0.00     9.92k     0.00%
  Latency Distribution (HdrHistogram - Recorded Latency)
 50.000%   55.00us
 75.000%   75.00us
 90.000%  102.00us
 99.000%  244.00us
 99.900%    2.87ms
 99.990%    5.41ms
 99.999%    6.33ms
100.000%    9.63ms
  ...
  99247 requests in 10.00s, 10.88MB read
  Connect: 64 opened, mean 6.28us, p50 3.00us, p99 90.00us, max 110.00us
Requests/sec:   9924.58
Transfer/sec:      1.09MB
Rate: target 10000 req/s, achieved 99.2%, max schedule lag 9.48ms
```

These percentiles are corrected for coordinated omission: a request the server delayed is measured from when it *should* have been sent. The `Rate:` line checks the schedule was met: 99.2% of the scheduled requests completed. Below 95% wperfk adds a warning with the likely cause, such as too few connections. [Reading the report](../reading-the-report.md) explains every line, including the long percentile spectrum trimmed here.

Pick `-c` so that the connections can carry the rate: each connection has one request (or one `-p` batch) in flight, so you need at least `rate × response time` connections. Too few, and the `Rate:` line says so.

## 3. Results for a script or CI job

```bash
wperfk -t2 -c16 -d5s -R 2000 --threshold 'p99<250ms,errors<0.1%' --json http://127.0.0.1:8080/ > result.json
echo $?   # 0: passed; 4: a threshold failed
```

`--json` prints one JSON object on stdout, and moves the human report to stderr. `--threshold` makes the exit code a verdict:

```json
{"tool":"wperfk","version":"0.1.0-dev","url":"http://127.0.0.1:8080/","mode":"rate","rate":2000,
 "requests":9971,"requests_per_sec":1994.17,"rate_achieved_pct":99.71,
 "errors":{"total":0,"connect":0,"read":0,"write":0,"timeout":0,"status":0,"mismatch":0,"reset":0},
 "status_codes":{"200":9971},"latency_unit":"us",
 "latency":{"min":39,"max":28320,"mean":185.01,"p50":74,"p90":112,"p99":1120,...},
 "thresholds":{"passed":true,"results":[...]}, ...}
```

Every field is described in [JSON output](../../reference/json-output.md); exit codes in [Exit codes](../../reference/exit-codes.md).

## Next

- [Reading the report](../reading-the-report.md): what each number means, and which to trust for what.
- [Load models](../concepts/load-models.md): when to use a closed loop and when a rate.
- [Ramps and stages](../../how-to/ramps-and-stages.md): find the rate where latency breaks.
- [Thresholds in CI](../../how-to/thresholds-in-ci.md): fail a pipeline on a latency or error budget.
