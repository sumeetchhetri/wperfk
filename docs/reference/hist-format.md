---
title: Histogram file format
sidebar_position: 5
description: The wperfk-hist 1 text format written by --hist-out and read by wperfk merge.
---

# Histogram file format

`--hist-out FILE` writes a run's totals and its four latency histograms in a line-based text format, `wperfk-hist 1`, which `wperfk merge` reads. It is plain text so it diffs, compresses and travels well, and other tools can read it.

```text
wperfk-hist 1
url http://127.0.0.1:8080/
rate 1000
threads 1
connections 8
runtime_us 3000136
requests 2986
bytes 343390
errors 0 0 0 0 0 0 0
schedule_lag_max_us 2590
reconnects 0
scheduled 3000
status 200 2986
hist latency 1 86400000000 3 28672
4021 3
4022 11
...
end
hist u_latency 1 86400000000 3 28672
...
end
hist connect 1 86400000000 3 28672
...
end
hist tls 1 86400000000 3 28672
end
```

## Lines

| Line | Meaning |
|---|---|
| `wperfk-hist 1` | Format and version: always the first line |
| `url U` | The run's URL |
| `rate N` | `-R` in req/s (0: closed loop) |
| `threads N`, `connections N` | `-t`, `-c` |
| `runtime_us N` | Measured time in µs |
| `requests N`, `bytes N` | Completed responses, bytes read |
| `errors C R W T S M X` | Error counts in this order: connect, read, write, timeout, status, mismatch, reset (files from before HTTP/2 support have six numbers, without reset) |
| `schedule_lag_max_us N` | Rate mode: worst schedule lag |
| `reconnects N` | Reconnects |
| `scheduled N` | Rate mode: requests the schedule called for (for `achieved`) |
| `status CODE N` | One line per status code seen |
| `hist NAME LOWEST HIGHEST SIGFIGS COUNTS_LEN` | Starts a histogram: `latency` (corrected), `u_latency` (uncorrected), `connect`, `tls`. The parameters are HdrHistogram's |
| `INDEX COUNT` | A non-empty bucket: HdrHistogram's bucket index and its count. Only non-zero buckets are written |
| `end` | Ends the histogram |

## Merging

`wperfk merge` sums `rate`, `threads`, `connections`, `requests`, `bytes`, `errors`, `reconnects`, `scheduled` and each status code; keeps the largest `schedule_lag_max_us` and `runtime_us` (the runs are concurrent); and adds the histograms' bucket counts index by index. The histograms of every file must have the same parameters (they do, for any wperfk version); a file whose histogram parameters differ is rejected as incompatible.

Files from different wperfk versions merge with each other: unknown lines are ignored and missing sections count as empty.

Per-target and per-stage statistics are not in the file.

## Reading it elsewhere

The bucket index layout is HdrHistogram's for these parameters (lowest 1, highest 86,400,000,000 µs, 3 significant digits), so HdrHistogram C or Java can rebuild an identical histogram: create one with the same parameters and add each `COUNT` at bucket `INDEX` (in HdrHistogram C, set `counts[INDEX]`, then recompute the totals). The [interval output](interval-format.md) uses the same parameters and indexes, as sparse JSON pairs.
