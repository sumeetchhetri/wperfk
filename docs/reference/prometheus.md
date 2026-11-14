---
title: Prometheus metrics
sidebar_position: 10
description: Every metric served at /metrics with --prometheus, with types and labels.
---

# Prometheus metrics

`--prometheus [HOST:]PORT` serves the Prometheus text format at `http://HOST:PORT/metrics` while the run lasts. HOST defaults to `127.0.0.1`; use `0.0.0.0` to allow remote scrapes.

| Metric | Type | Labels | Meaning |
|---|---|---|---|
| `wperfk_info` | gauge (1) | `version`, `mode`, `url` | Run configuration |
| `wperfk_running` | gauge | | 1 while the load test runs |
| `wperfk_elapsed_seconds` | gauge | | Measured time so far (0 during warm-up) |
| `wperfk_connections` | gauge | | Configured connections |
| `wperfk_target_rate` | gauge | | Configured `-R` rate in req/s (0: closed loop) |
| `wperfk_requests_total` | counter | | Completed responses |
| `wperfk_bytes_total` | counter | | Bytes read |
| `wperfk_errors_total` | counter | `type`: `connect`, `read`, `write`, `timeout`, `status`, `mismatch`, `reset` | Errors by type |
| `wperfk_responses_total` | counter | `code` | Responses by status code |
| `wperfk_latency_seconds` | summary | `quantile`: 0.5, 0.9, 0.99, 0.999 | Response latency, CO-corrected with `-R`; with `_sum` and `_count` |

## Semantics

- Values are read from the threads without locks, so they are approximate while the run goes on. The final results (report, `--json`) are exact.
- Counters and the latency summary cover the measured run: they restart when `--warmup` ends.
- The summary is cumulative over the run, not windowed. For latency over time, use [interval output](interval-format.md), whose histograms are exact and mergeable.
- The endpoint exists only while wperfk runs. Scrape more often than the run lasts; Prometheus treats the disappearance as a target going down.

## Scrape configuration

```yaml
scrape_configs:
  - job_name: wperfk
    scrape_interval: 1s
    static_configs:
      - targets: ['loadgen-1:9100', 'loadgen-2:9100']
```

Rate panels: `rate(wperfk_requests_total[10s])`. Errors per type: `rate(wperfk_errors_total[10s])`. Across load generators, sum the counters; the latency summaries cannot be combined, so use interval output (merged) for latency across machines.
