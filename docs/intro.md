---
title: Introduction
sidebar_position: 1
description: wperfk is wrk and wrk2 in one static binary for every OS, with CO-corrected latency, HTTP/1.1, HTTP/2 and HTTP/3.
---

# wperfk

wperfk is an HTTP load generator: one small, multi-threaded C binary that sends requests to an endpoint as hard or as precisely as you ask, and tells you how fast the endpoint answered. It runs on Linux, macOS, Windows and FreeBSD, and every release ships as a single static file.

It merges the two tools most engineers reach for, and adds what they lack:

- **wrk's closed loop**: as many requests as the server can answer, from a fixed number of connections.
- **wrk2's open loop**: a constant request rate, with latency corrected for coordinated omission, so a stalled server shows up in the percentiles instead of hiding.
- **Ramps and steps** in one continuous run, **thresholds** that fail a CI job, **per-target statistics**, **interval output**, and **exact merging** of results from several machines.
- **HTTP/1.1 pipelining, HTTP/2 and HTTP/3**, TLS and mutual TLS, Unix sockets.
- **The wrk Lua API**, so existing wrk and wrk2 scripts run unchanged; or no script at all, with target files and HAR import.

```bash
wperfk -t4 -c100 -d30s https://api.example.com/health                    # closed loop: max throughput
wperfk -t4 -c100 -d30s -R 2000 --latency https://api.example.com/health  # open loop: 2000 req/s, corrected latency
```

wperfk is the load engine of [GATF](GATF.md), which adds scenarios, reports and distributed workers on top. wperfk itself stays a fast, portable HTTP engine.

## Where to start

| If you want to | Read |
|---|---|
| Install wperfk and run a first test | [Getting started](guide/getting-started/index.md) |
| Understand what the numbers mean | [Reading the report](guide/reading-the-report.md) and [Concepts](guide/concepts/index.md) |
| Do one specific thing | [How-to guides](how-to/index.md) |
| Look up an option, a JSON field, the Lua API or an exit code | [Reference](reference/index.md) |
| Move from wrk, wrk2, vegeta or autocannon | [Migration](guide/migration/index.md) |
| Fix a problem | [Troubleshooting and FAQ](guide/troubleshooting.md) |
| See how wperfk compares with k6, oha, vegeta and others | [Comparison](COMPARISON.md) |

The whole map is on the [documentation home](guide/index.md).

## Status

wperfk is **alpha**: `0.1-alpha` is the current release, and the features documented here are on `main`. Options and output formats are stable in intent, and new fields are only ever added: readers of `--json` and `--interval-out` should ignore keys they don't know. See the [release notes](release-notes/unreleased.md).

wperfk is open source under the Apache License 2.0: [github.com/sumeetchhetri/wperfk](https://github.com/sumeetchhetri/wperfk). It is based on wrk2, keeps its full git history, and re-implements independently what wrk added after its licence changed; the reasoning is in the [README](../README.md#why-not-wrk3-licence-note).
