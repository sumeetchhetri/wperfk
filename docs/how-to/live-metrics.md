---
title: Live progress and Prometheus
sidebar_position: 17
description: Watch a run while it goes - progress lines on stderr, and a Prometheus /metrics endpoint for dashboards.
---

# Live progress and Prometheus

## Progress lines

```bash
wperfk -t4 -c100 -d10m -R 5000 --progress 5s URL
```

Every 5 seconds, a line on stderr:

```text
  [run     5.0s] 24990 requests, 4998 req/s, 0 errors
  [run    10.0s] 49985 requests, 4999 req/s, 0 errors
```

Requests so far, the rate over the last period, and errors so far. On stderr, so it never mixes with `--json` on stdout.

## Prometheus

```bash
wperfk -t4 -c100 -d10m -R 5000 --prometheus 0.0.0.0:9100 URL
```

Serves `/metrics` on the given address (default host `127.0.0.1`, so `--prometheus 9100` is local only) for as long as the run lasts:

```text
wperfk_info{version="0.1.0-dev",mode="rate",url="http://127.0.0.1:8080/"} 1
wperfk_running 1
wperfk_elapsed_seconds 1.530
wperfk_connections 4
wperfk_target_rate 500
wperfk_requests_total 763
wperfk_bytes_total 87745
wperfk_errors_total{type="connect"} 0
wperfk_errors_total{type="timeout"} 0
wperfk_responses_total{code="200"} 763
wperfk_latency_seconds{quantile="0.5"} 0.000095
wperfk_latency_seconds{quantile="0.99"} 0.000323
wperfk_latency_seconds_sum 0.077297
wperfk_latency_seconds_count 763
```

All metrics are in the [Prometheus metrics reference](../reference/prometheus.md). Things to know:

- Values are read live without locks, so they are approximate while the run goes on. The final numbers are in the report and `--json`.
- Counters restart when `--warmup` ends.
- The endpoint stops with the process: set a scrape interval shorter than the run, or the last values are lost. For a short run, the final `--json` is the reliable result.
- The latency summary is cumulative over the run. For latency over time with exact percentiles, use [interval output](interval-output.md).

## Which to use

| Need | Use |
|---|---|
| Watch a run in a terminal | `--progress` |
| A live dashboard (Grafana) | `--prometheus` |
| Exact latency over time, for analysis or a report | `--interval-out` |
| The final result | `--json` |
