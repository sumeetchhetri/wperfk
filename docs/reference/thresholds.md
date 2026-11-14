---
title: Thresholds
sidebar_position: 8
description: The --threshold expression syntax - metrics, operators, units - and how thresholds are evaluated.
---

# Thresholds

```text
--threshold 'METRIC OP VALUE[,METRIC OP VALUE]...'
```

Repeatable, or comma-separated in one argument. `OP` is `<`, `<=`, `>` or `>=`. Spaces are not needed. Any failed threshold makes the exit code 4. Thresholds work the same on a run and on `wperfk merge`.

## Metrics

| Metric | Value | Unit of VALUE |
|---|---|---|
| `pN`: `p50`, `p95`, `p99`, `p99.9` (or `p99_9`), any N with 0 < N ≤ 100 | Latency at that percentile | `us`, `ms` (default) or `s` |
| `mean`, `min`, `max`, `stdev` | Latency statistics | `us`, `ms` (default) or `s` |
| `rps` | Requests per second | Number; `k`, `M` suffixes |
| `requests` | Completed responses | Number; `k`, `M` suffixes |
| `errors` | A count (`errors<10`), or with `%` a percentage (`errors<0.1%`) | Count or % |
| `achieved` | Rate mode: completed requests as a % of those scheduled | % (the `%` is optional) |
| `lag` | Rate mode: worst schedule lag | `us`, `ms` (default) or `s` |

- **Latency** is the reported latency: CO-corrected in rate mode, and after `--warmup` (and, in a plain `-R` run longer than 10 s, after calibration).
- **errors** counts every error type: connect, read, write, timeout, status (≥ 400), mismatch and reset. As a percentage, it is errors ÷ (responses + connect, read, write and timeout errors), so failed requests that never got a response count too.
- **achieved** and **lag** need `-R` or rate `--stages`; wperfk rejects them in a closed loop.

## Examples

```bash
--threshold 'p99<250ms'
--threshold 'p99<250ms,p99.9<1s,max<5s'
--threshold 'errors<0.1%' --threshold 'errors<=10'
--threshold 'rps>=1k'
--threshold 'achieved>=95%,lag<50ms'
--threshold 'p50<800us'
```

## Evaluation

- Thresholds are checked once, on the final results.
- A metric with no data fails: for example any latency threshold when no request completed.
- The report prints each threshold with `PASS` or `FAIL` and the measured value; `--json` has them in `thresholds` ([JSON output](json-output.md#thresholds)), with `actual` and `limit` in µs for latency and lag, in % for `achieved` and percentage `errors`.
- Exit code 4 has lower priority than 1, 2 and 3: a run that hit `--bailout` exits 2 even if thresholds failed too ([Exit codes](exit-codes.md)).

There is no early abort on a threshold: use `--bailout` to stop on errors.
