---
title: Histograms and merging
sidebar_position: 7
description: How wperfk records latency in HdrHistograms, why merged percentiles are exact, and what each output keeps.
---

# Histograms and merging

## HdrHistogram

wperfk records every latency sample in an [HdrHistogram](https://hdrhistogram.github.io/HdrHistogram/): a fixed-size array of buckets covering 1 µs to 24 hours with 3 significant digits, so every recorded value is exact to 0.1% (a 10 ms response is recorded as somewhere in 10.00–10.01 ms). Recording is a counter increment, so it costs the same at a million requests per second as at one, and memory does not grow with the run.

Each thread has its own histograms: corrected latency, uncorrected latency, connect time and TLS time. Per-target histograms (with `--targets`) use 2 significant digits (1% resolution) to keep memory down, about 31 KB per target per thread; they are kept only with `--json` or `--latency`, and capped at 256 MB in total, past which later targets report `"latency": null` and a warning.

At the end, the threads' histograms are added bucket by bucket, and percentiles are read from the sum.

## Why merged percentiles are exact

You cannot average percentiles. If one machine's p99 is 10 ms and another's 100 ms, the combined p99 is not 55 ms: it depends on how many samples each had and how they were spread. Most tools that "merge" results average them anyway, or keep every sample (large files).

wperfk merges histograms instead. Adding two histograms' bucket counts gives exactly the histogram of the pooled samples, so percentiles read from the sum are those of all the samples together. That is how threads are combined within a run, how `wperfk merge` combines runs from several machines, and how `wperfk merge --intervals` combines interval lines:

| Output | What it keeps | Merge with |
|---|---|---|
| `--hist-out FILE` | The run's totals (requests, bytes, errors, status codes, schedule) and its four histograms, in the [`wperfk-hist 1`](../../reference/hist-format.md) text format | `wperfk merge [--json] [--threshold …] FILE…` |
| `--interval-out FILE` | One JSON line per interval: counts, errors, status codes, stage, and the latency histogram as sparse `[index, count]` pairs ([format](../../reference/interval-format.md)) | `wperfk merge --intervals FILE…` (lines with the same interval index) |
| `--json` | Totals and percentiles, not buckets | Not mergeable: use one of the above |

The sparse interval histograms use the same bucket index layout as HdrHistogram C and Java for these parameters, so other tools can merge or plot them too.

Per-stage and per-target statistics are not carried through `--hist-out` and `merge`; the totals are. For distributed per-endpoint results, evaluate each node's `--json`, or run one wperfk per endpoint and merge those.

## Reading a histogram yourself

`--latency` prints the full percentile spectrum in HdrHistogram's standard text format, which the [HdrHistogram plotter](https://hdrhistogram.github.io/HdrHistogram/plotFiles.html) draws as a latency-by-percentile curve. Plotting several runs on one chart is the clearest way to compare them: two runs can share a p99 and differ by ten times at p99.9.
