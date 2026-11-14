---
title: Distributed runs
sidebar_position: 16
description: Generate load from several machines and combine the results exactly with --hist-out and wperfk merge.
---

# Distributed runs

When one client machine cannot generate the load (its CPU saturates, or it runs out of ports), run wperfk on several and merge the results. The merge adds histogram buckets, so the combined percentiles are exactly those of all the requests together, not an average of percentiles.

## 1. Run every node

Give each node its share of the rate, the same duration, and its own output file:

```bash
# on each of 3 nodes, for 30,000 req/s in total
wperfk -t8 -c600 -d5m -R 10000 --hist-out node-$(hostname).hist --json URL > node-$(hostname).json
```

- **Start them together.** wperfk starts sending as soon as it runs, so start-time skew between nodes counts against the overlap. Start them with one orchestration command (ssh in parallel, a CI matrix, a Kubernetes Job), and use `--warmup` to cover the skew.
- **Same options everywhere** except the rate split, so the histograms are compatible.
- Use `--stages` with the per-node rates (each target divided by the node count) for a shaped distributed run.

## 2. Merge

```bash
wperfk merge node-*.hist                       # text report
wperfk merge --json node-*.hist > merged.json  # same shape as a run's --json, with "stopped_by": "merged"
```

The merged report has the summed requests, bytes, errors, status codes, reconnects and schedule, and the percentiles of the combined histograms: corrected and uncorrected latency, connect and TLS. `achieved` is computed from the summed schedules.

```text
Merged 2 results for http://127.0.0.1:8080/
  2 threads and 16 connections in total
  Latency Distribution (HdrHistogram - Recorded Latency)
 50.000%   72.00us
 75.000%   88.00us
 90.000%  143.00us
 99.000%  210.00us
 ...
  5971 requests in 3.00s, 670.57KB read
Requests/sec:   1990.24
Rate: target 2000 req/s, achieved 99.5%, max schedule lag 2.59ms
```

## 3. Gate the merged result

```bash
wperfk merge --json --threshold 'p99<250ms,errors<0.1%' --threshold 'achieved>=95%' node-*.hist > merged.json
```

Same thresholds and exit codes as a run. Never gate on per-node percentiles and combine the verdicts: a node with few slow requests can hide a tail that only shows in the pooled data.

## 4. Time series across nodes

Add `--interval-out node-N.jsonl` on every node, then:

```bash
wperfk merge --intervals node-*.jsonl > merged.jsonl
```

Lines with the same `interval` index are added together (`nodes` says how many were merged into each). Intervals are aligned to each node's run origin, so this relies on the nodes starting together. See [Interval output](interval-output.md).

## What is not merged

Per-target and per-stage statistics are not in the hist files: read them from each node's `--json`. The file format is described in [Histogram file format](../reference/hist-format.md); old and new files merge with each other (unknown lines are ignored, missing sections count as empty).

## Orchestration

wperfk merges results; it does not start remote nodes. Use your usual tools (ssh, Ansible, a CI matrix, Kubernetes), or [GATF](../GATF.md), whose distributed workers run wperfk and merge for you.
