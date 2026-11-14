---
title: From vegeta
sidebar_position: 3
description: Running vegeta-style constant-rate attacks with wperfk - target files, rate units, results and merging.
---

# From vegeta

vegeta and wperfk's rate mode answer the same question, latency at a constant rate, and wperfk reads vegeta's target files. The main differences: wperfk sends from a fixed pool of connections in a C event loop instead of goroutines, keeps HdrHistograms instead of a per-request log, and has a closed loop and Lua scripting as well.

## Command lines

| vegeta | wperfk |
|---|---|
| `echo "GET http://host/" \| vegeta attack -rate=500/1s -duration=30s \| vegeta report` | `wperfk -R 500/1s -d30s http://host/` |
| `vegeta attack -targets=targets.txt -rate=1000 -duration=1m` | `wperfk -R 1000 -d1m --targets targets.txt` |
| `-rate=3000/1m` | `-R 3000/1m` (also `50/1s`, `5/100ms`) |
| `-header 'Authorization: Bearer x'` | `-H 'Authorization: Bearer x'` |
| `-body body.json` | `--body-file body.json` |
| `-timeout 5s` | `--timeout 5s` |
| `-http2` / `-h2c` | `--http2` / `--h2c` |
| `-keepalive=false` | `--no-keepalive` |
| `-insecure` | Default: wperfk verifies certificates only with `--verify` |
| `-root-certs ca.pem`, `-cert`, `-key` | `--cacert ca.pem`, `--cert`, `--key` |
| `-resolvers`, a hosts file | `--resolve host:port:addr` (repeatable) |
| `-workers`, `-max-workers` | `-t` (threads) and `-c` (connections): choose enough connections to carry the rate |
| `vegeta report -type=json` | `--json` |
| `vegeta report -type='hist[0,10ms,50ms]'` | `--latency` (full percentile spectrum) |

## Target files

wperfk reads vegeta's HTTP target format unchanged: a request line, headers, an optional `@file` body, and a blank line between targets. Targets are sent round-robin per thread, with requests, errors and latency [per target](../../how-to/targets-and-har.md#per-target-statistics). Targets may span several origins. HAR files work as target files too. The full grammar is in [Targets file format](../../reference/targets-format.md).

vegeta's JSON target format is not supported; convert it to the HTTP format.

## Results

vegeta writes one result per request and computes reports from them. wperfk aggregates as it goes, so memory and disk do not grow with the rate or the duration:

- `--json` instead of `vegeta report -type=json`.
- `--interval-out` for a time series, one JSON line per second with exact histograms, instead of plotting the per-request log.
- `--hist-out` on each machine and `wperfk merge` instead of `vegeta report` over several result files: merged percentiles are exact ([how](../concepts/histograms.md)).

What you give up: a record of every individual request. If you need one, a Lua `response()` can log what you need, at a cost in throughput.

## Rate and connections

vegeta grows its worker pool when responses are slow. wperfk uses the connections you give it: each one carries one request (or one `-p` batch) at a time. If the rate is not reached, the `Rate:` line says so and suggests a `-c`. Size it at about `rate × expected response time × 2`.
