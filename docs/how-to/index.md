---
title: How-to guides
sidebar_position: 1
description: One task per page - throughput, latency at a rate, ramps, CI thresholds, targets, scripts, protocols, TLS, scale, metrics and builds.
---

# How-to guides

Each guide does one task, start to finish.

## Load and measure

| Guide | Task |
|---|---|
| [Measure maximum throughput](max-throughput.md) | Most requests per second at a concurrency (closed loop) |
| [Test latency at a constant rate](constant-rate.md) | Latency users see at a traffic level (open loop, CO-corrected) |
| [Ramps and stages](ramps-and-stages.md) | Ramp up, hold, step, spike; find the knee |
| [Thresholds in CI](thresholds-in-ci.md) | Fail a job on latency, errors or throughput |
| [Check responses](check-responses.md) | Count wrong status codes and bodies; stop early |

## Requests

| Guide | Task |
|---|---|
| [Many requests without a script](targets-and-har.md) | Targets files and HAR, with statistics per request |
| [Targets on several origins](multiple-origins.md) | API, auth and CDN in one run |
| [Lua scripts](lua-scripts.md) | Dynamic requests, tokens, unique ids, think time, reports |

## Protocols and connections

| Guide | Task |
|---|---|
| [HTTP/1.1 pipelining](pipelining.md) | Several requests per connection at once |
| [HTTP/2 and HTTP/3](http2-and-http3.md) | h2, h2c and h3 with concurrent streams |
| [gRPC (unary)](grpc.md) | A unary gRPC method over HTTP/2 |
| [TLS, mutual TLS and name overrides](tls.md) | Verification, client certificates, SNI, `--resolve` |
| [Many connections](many-connections.md) | Tens of thousands of connections from one machine |
| [Unix sockets](unix-sockets.md) | A server on a Unix domain socket |

## Scale and observe

| Guide | Task |
|---|---|
| [Distributed runs](distributed-runs.md) | Load from several machines, merged exactly |
| [Live progress and Prometheus](live-metrics.md) | Watch a run; a /metrics endpoint |
| [Interval output (time series)](interval-output.md) | Latency and counts per second, mergeable |
| [Same-host benchmarks](same-host-benchmarks.md) | Client and server on one machine: pinning and `--busy-poll` |

## Build and verify

| Guide | Task |
|---|---|
| [Build from source](build-from-source.md) | Linux, macOS, FreeBSD, Windows; HTTP/3; tests |
| [Benchmark wperfk itself](benchmark-wperfk.md) | Compare with wrk, wrk2, oha and others; the CI gate |
