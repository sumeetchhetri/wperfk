---
title: Interval output (time series)
sidebar_position: 18
description: Write one JSON line per interval with counts, errors and exact histograms, plot latency over time, and merge nodes per interval.
---

# Interval output (time series)

An end-of-run summary hides when things happened: the GC pause at minute 3, the autoscaler at minute 7. `--interval-out` writes one JSON line per interval as the run goes:

```bash
wperfk -t4 -c100 -d10m -R 5000 --interval-out run.jsonl --interval 1s URL
```

- `--interval-out FILE` (or `-` for stderr). `--interval` sets the length: `500ms`, `1s` (default), `5s`, `1m`; at least 100 ms.
- Each line is written when its interval ends, the last one (partial) when the run ends. A reader can tail the file.
- Intervals are aligned to the run origin (the end of `--warmup`), so lines from several nodes with the same `interval` index cover the same period.

## A line

```json
{"interval":3,"start_us":3000000,"end_us":4000000,"nodes":1,"stage":null,
 "requests":9950,"bytes":1691500,"errors":{"total":0,"connect":0,"read":0,"write":0,"timeout":0,"status":0,"mismatch":0,"reset":0},
 "status_codes":{"200":9950},
 "latency":{"min":42,"max":320,"mean":75.6,"stdev":17.54,"p50":75,"p75":82,"p90":91,"p99":127,"p99_9":279,"p99_99":320,"p99_999":320,
            "hist":{"lowest":1,"highest":86400000000,"sigfigs":3,"count":9950,"counts":[[42,1],[46,3],[47,2],"…"]}},
 "latency_uncorrected":{"…":"same shape"}}
```

A response belongs to the interval in which it completed. `stage` is the `--stages` stage running at `start_us`. `hist.counts` are HdrHistogram bucket counts as sparse `[index, count]` pairs. Every field is in [Interval output format](../reference/interval-format.md).

## Plot latency over time

The lines are plain JSON: any tool reads them. With Python:

```python
import json
import matplotlib.pyplot as plt

lines = [json.loads(l) for l in open("run.jsonl")]
t = [l["start_us"] / 1e6 for l in lines]
for p in ("p50", "p99", "p99_9"):
    plt.plot(t, [l["latency"][p] / 1000 for l in lines], label=p)
plt.xlabel("s"); plt.ylabel("ms"); plt.legend(); plt.show()
```

Or with `jq`, as CSV for a spreadsheet:

```bash
jq -r '[.interval, .requests, .errors.total, .latency.p50, .latency.p99] | @csv' run.jsonl
```

## Exact sums

The lines add up exactly to the run: their counts to the totals, and their histograms to the latency histogram. One exception: a plain `-R` run longer than 10 s drops its first 10 s from the final histogram ([calibration](../guide/concepts/scheduling.md#calibration)) but not from the lines.

To get the percentiles of a longer period (a minute, a stage), add the lines' `hist.counts` (same index → add counts) and read percentiles from the sum, never average the lines' percentiles. `wperfk merge --intervals` does the adding for lines of the same index.

## Several nodes

```bash
wperfk merge --intervals node1.jsonl node2.jsonl node3.jsonl > run.jsonl
```

Lines with the same `interval` are merged into one line of the same format, with `nodes` set to how many were merged. Every line is written, empty intervals too, so a missing index means a node fell behind or stopped.

## For other tools

Keys may appear in any order and new keys may be added: ignore keys you don't know. The histogram parameters (`lowest` 1, `highest` 86400000000, `sigfigs` 3) and the index layout are HdrHistogram's, so HdrHistogram C and Java can rebuild the histogram from the pairs. GATF's live view reads these lines ([GATF integration](../GATF.md)).
