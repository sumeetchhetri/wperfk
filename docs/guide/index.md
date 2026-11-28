---
title: Documentation home
sidebar_position: 1
description: The map of the wperfk documentation - every page, grouped by what you want to do.
---

# Documentation home

## Learn

| Page | |
|---|---|
| [Introduction](../intro.md) | What wperfk is, in one page |
| [Getting started](getting-started/index.md): [Install](getting-started/install.md) · [First run](getting-started/first-run.md) | From download to a first constant-rate test and JSON |
| [Reading the report](reading-the-report.md) | Every line of the report, and which number answers which question |

## Understand

| Page | |
|---|---|
| [Load models](concepts/load-models.md) | Closed loop vs constant rate, and which to use |
| [Coordinated omission](concepts/coordinated-omission.md) | Why latency must be corrected, and how |
| [Scheduling and the target rate](concepts/scheduling.md) | The schedule, timer precision, lag and achieved %, no calibration |
| [Connections](concepts/connections.md) | Threads, keep-alive, reconnects, errors, client limits |
| [Protocols](concepts/protocols.md) | HTTP/1.1 pipelining, HTTP/2, HTTP/3 |
| [Histograms and merging](concepts/histograms.md) | HdrHistogram and exact merges |

## Do

| Page | |
|---|---|
| [Measure maximum throughput](../how-to/max-throughput.md) | Closed-loop capacity |
| [Test latency at a constant rate](../how-to/constant-rate.md) | Latency at a traffic level |
| [Ramps and stages](../how-to/ramps-and-stages.md) | Load shapes and the knee |
| [Thresholds in CI](../how-to/thresholds-in-ci.md) | Pass/fail on SLOs |
| [Check responses](../how-to/check-responses.md) | Status and body checks, bailout |
| [Many requests without a script](../how-to/targets-and-har.md) | Targets files, HAR, per-target statistics |
| [Targets on several origins](../how-to/multiple-origins.md) | API, auth and CDN in one run |
| [Lua scripts](../how-to/lua-scripts.md) | Dynamic requests, tokens, reports |
| [HTTP/1.1 pipelining](../how-to/pipelining.md) | `-p` batches |
| [HTTP/2 and HTTP/3](../how-to/http2-and-http3.md) | h2, h2c, h3 and streams |
| [gRPC (unary)](../how-to/grpc.md) | gRPC over HTTP/2 without a gRPC library |
| [TLS, mutual TLS and name overrides](../how-to/tls.md) | Verification, client certs, SNI, `--resolve` |
| [Many connections](../how-to/many-connections.md) | File descriptors, ports, `--source-ip` |
| [Unix sockets](../how-to/unix-sockets.md) | A server on a socket file |
| [Distributed runs](../how-to/distributed-runs.md) | Several machines, merged exactly |
| [Live progress and Prometheus](../how-to/live-metrics.md) | Watch a run |
| [Interval output (time series)](../how-to/interval-output.md) | Latency over time |
| [Same-host benchmarks](../how-to/same-host-benchmarks.md) | Pinning and `--busy-poll` |
| [Build from source](../how-to/build-from-source.md) | All platforms, HTTP/3, tests |
| [Benchmark wperfk itself](../how-to/benchmark-wperfk.md) | The comparison harness and CI gate |

## Look up

| Page | |
|---|---|
| [Command line](../reference/cli.md) | Every option |
| [JSON output](../reference/json-output.md) | Every `--json` field |
| [Interval output format](../reference/interval-format.md) | `--interval-out` lines |
| [Histogram file format](../reference/hist-format.md) | `--hist-out` files |
| [Lua API](../reference/lua-api.md) | The scripting API |
| [Targets file format](../reference/targets-format.md) | `--targets` and HAR |
| [Thresholds](../reference/thresholds.md) | `--threshold` syntax |
| [Exit codes](../reference/exit-codes.md) | What each code means |
| [Prometheus metrics](../reference/prometheus.md) | `/metrics` |
| [Platforms and release assets](../reference/platforms.md) | OSes, builds, assets |

## Move and compare

| Page | |
|---|---|
| [Migration](migration/index.md): [wrk and wrk2](migration/from-wrk.md) · [vegeta](migration/from-vegeta.md) · [autocannon](migration/from-autocannon.md) | What carries over |
| [Comparison with other tools](../COMPARISON.md) | k6, Gatling, Locust, JMeter, oha, vegeta and more; the roadmap |
| [GATF integration](../GATF.md) | wperfk as GATF's load engine: scope split and contract |
| [Troubleshooting and FAQ](troubleshooting.md) | Errors and surprising numbers |
| [Release notes](../release-notes/unreleased.md) | What changed |
