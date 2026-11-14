---
title: Interval output format
sidebar_position: 4
description: The JSON lines written by --interval-out and wperfk merge --intervals, field by field.
---

# Interval output format

`--interval-out FILE` writes one JSON object per line (JSON Lines), one line per interval of `--interval` (default 1 s, at least 100 ms). `wperfk merge --intervals` reads and writes the same format.

```json
{"interval":0,"start_us":0,"end_us":1000000,"nodes":1,"stage":null,"requests":985,"bytes":113275,
 "errors":{"total":0,"connect":0,"read":0,"write":0,"timeout":0,"status":0,"mismatch":0,"reset":0},
 "status_codes":{"200":985},
 "latency":{"min":42,"max":320,"mean":75.60,"stdev":17.54,"p50":75,"p75":82,"p90":91,"p99":127,
            "p99_9":279,"p99_99":320,"p99_999":320,
            "hist":{"lowest":1,"highest":86400000000,"sigfigs":3,"count":985,"counts":[[42,1],[46,3],[47,2],[48,5]]}},
 "latency_uncorrected":{"min":38,"…":"same shape"}}
```

(Shown on several lines here; each record is one line in the file.)

## Fields

| Field | Type | Meaning |
|---|---|---|
| `interval` | number | Index of the interval, from 0, counted from the run origin |
| `start_us`, `end_us` | number | Interval bounds in µs since the run origin (the end of `--warmup`). The last line is partial: its `end_us` is the run's end |
| `nodes` | number | How many lines were merged into this one: 1 for a run's own lines |
| `stage` | number or null | The `--stages` stage (0-based) running at `start_us`; an interval can span a stage change. `null` without `--stages` |
| `requests` | number | Responses completed in the interval |
| `bytes` | number | Bytes read in the interval |
| `errors` | object | As in [`--json`](json-output.md#errors), for this interval |
| `status_codes` | object | As in `--json`, for this interval |
| `latency` | object | Latency of the responses completed in the interval, µs: `min`, `max`, `mean`, `stdev`, `p50` … `p99_999` (as in `--json`), plus `hist`. CO-corrected in rate mode |
| `latency_uncorrected` | object | Same shape, measured from the actual send. Present only in rate mode |

### `hist`

| Field | Meaning |
|---|---|
| `lowest`, `highest`, `sigfigs` | HdrHistogram parameters: always 1, 86400000000 and 3 (the same as [`--hist-out`](hist-format.md)) |
| `count` | Number of samples |
| `counts` | Non-empty buckets as `[index, count]` pairs, ascending by index. The index is HdrHistogram's bucket index for these parameters |

## Rules

- A response belongs to the interval in which it **completed**.
- Every interval gets a line, even an empty one, so a missing index means a writer fell behind or stopped.
- Each line is flushed when its interval ends, so a reader can tail the file while the run goes on.
- The lines add up exactly to the run's totals and latency histogram, except that a plain `-R` run longer than 10 s drops its first 10 s from the final histogram (calibration) but not from the lines.
- To merge lines (from several nodes, or several intervals into a longer period): add `requests`, `bytes`, `errors`, `status_codes`, `count`, and the `counts` pairs with the same index; then read percentiles from the summed buckets. Never average percentiles. `wperfk merge --intervals` does this for lines with the same `interval`.
- Keys may appear in any order, and later versions may add keys: readers should ignore keys they don't know. wperfk's own reader does both.
