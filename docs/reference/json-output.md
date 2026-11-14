---
title: JSON output
sidebar_position: 3
description: Every field of wperfk --json, with types, units and when each is null.
---

# JSON output

`--json` prints one JSON object on stdout when the run ends; the text report and anything a Lua script prints go to stderr. `wperfk merge --json` prints the same shape. Latencies are in microseconds (`latency_unit` is `"us"`). Keys appear in the order below; new keys may be added in later versions, so ignore keys you don't know. On Windows the output has CRLF line endings, and is still valid JSON.

```json
{"tool":"wperfk","version":"0.1.0-dev","url":"http://127.0.0.1:8080/","mode":"rate","rate":2000,
 "threads":2,"connections":16,"duration_s":5,"pipeline":1,"warmup_s":0,"requests_limit":0,"bailout":0,
 "stopped_by":"duration","protocol":"http/1.1","runtime_us":5000075,
 "requests":9971,"bytes":1146665,"requests_per_sec":1994.17,"bytes_per_sec":229329.56,
 "rate_achieved_pct":99.71,"schedule_lag_max_us":20374,"rate_limited_by":"none",
 "errors":{"total":0,"connect":0,"read":0,"write":0,"timeout":0,"status":0,"mismatch":0,"reset":0},
 "status_codes":{"200":9971},"latency_unit":"us",
 "latency":{"min":39,"max":28320,"mean":185.01,"stdev":1290.09,"p50":74,"p75":83,"p90":112,"p99":1120,
            "p99_9":22895,"p99_99":27743,"p99_999":28335},
 "latency_uncorrected":{"min":28,"max":28320,"mean":137.31,"…":"…"},
 "reconnects":0,"connections_opened":16,"tls_handshakes":0,
 "connect":{"min":4,"max":27,"mean":8.06,"…":"…"},"tls":{"min":0,"…":"…"},
 "stages":null,"targets":null,"origins":null,
 "thresholds":{"passed":true,"results":[]}}
```

## Run

| Field | Type | Meaning |
|---|---|---|
| `tool` | string | Always `"wperfk"` |
| `version` | string | wperfk's version |
| `url` | string | The URL (with `--targets` and no URL: the first target's) |
| `mode` | string | `"closed"` or `"rate"` |
| `rate` | number | `-R` in req/s; with rate `--stages`, the plan's peak; 0 in closed loop |
| `threads`, `connections` | number | `-t`, `-c` (with connection `--stages`: the plan's peak) |
| `duration_s` | number | `-d` in seconds (with `--stages`: the plan's length) |
| `pipeline` | number | `-p` |
| `warmup_s` | number | `--warmup` in seconds |
| `requests_limit` | number | `-n` (0: none) |
| `bailout` | number | `--bailout` (0: none) |
| `stopped_by` | string | `"duration"`, `"requests"` (`-n` reached), `"bailout"`, `"signal"` (Ctrl+C, SIGTERM), or `"merged"` for `wperfk merge` |
| `protocol` | string | `"http/1.1"`, `"h2"`, `"h2c"` or `"h3"` |
| `runtime_us` | number | Measured time, after `--warmup` |

## Volume

| Field | Type | Meaning |
|---|---|---|
| `requests` | number | Completed responses |
| `bytes` | number | Bytes read: after TLS for HTTP/1.1 and HTTP/2 (frames), UDP payloads for HTTP/3 |
| `requests_per_sec`, `bytes_per_sec` | number | Per second of `runtime_us` |
| `status_codes` | object | Responses per status code: `{"200": 9950, "503": 12}` |

## Rate mode

`null` in closed loop.

| Field | Type | Meaning |
|---|---|---|
| `rate_achieved_pct` | number | Completed requests as a % of those the schedule called for |
| `schedule_lag_max_us` | number | The furthest any request was sent behind its scheduled time |
| `rate_limited_by` | string | `"none"` (≥ 95% achieved), `"connections"` (the connections could not carry the rate at the measured response time), `"unknown"` (the server or the client's CPU could not keep up) |

## Errors

`errors` is an object; `total` is the sum of the others.

| Field | Counts |
|---|---|
| `connect` | Connections that could not be opened (including failed TLS or QUIC handshakes) |
| `read` | Failed reads (resets mid-response, TLS errors, malformed responses; a `GOAWAY` with an error code) |
| `write` | Failed writes |
| `timeout` | Checks that found a request in flight past `--timeout` (every 2 s) |
| `status` | Responses with status ≥ 400 |
| `mismatch` | `--expect-status` / `--expect-body` failures |
| `reset` | HTTP/2 and HTTP/3 streams the server reset |

## Latency

`latency`, `latency_uncorrected`, `connect` and `tls` are latency objects:

| Key | Meaning |
|---|---|
| `min`, `max`, `mean`, `stdev` | µs |
| `p50`, `p75`, `p90`, `p99`, `p99_9`, `p99_99`, `p99_999` | Percentiles in µs (`p99_9` is p99.9) |

- `latency` is the reported latency: corrected for coordinated omission in rate mode; in a plain `-R` run longer than 10 s, from the calibration point on.
- `latency_uncorrected` is measured from each request's actual send. In closed loop it equals `latency`.
- `connect` is the TCP connect time and `tls` the TLS handshake after it, one sample per connection opened. With HTTP/3 both hold the QUIC handshake. All zeros when nothing was measured.

## Connections

| Field | Meaning |
|---|---|
| `reconnects` | New connections not caused by an error: the server closed (`Connection: close`, idle timeout with nothing in flight), `--no-keepalive`, `GOAWAY` |
| `connections_opened` | All connections opened, including reconnects |
| `tls_handshakes` | TLS (or QUIC) handshakes completed |

## Stages

`null` without `--stages`, else one object per stage, in order:

| Field | Meaning |
|---|---|
| `duration_s` | Stage length in seconds (0 for a step) |
| `from`, `to` | Target at the start and end of the stage |
| `unit` | `"req/s"` or `"connections"` |
| `requests` | Responses completed during the stage |
| `achieved_pct` | Rate stages: % of the requests the curve scheduled; `null` for connection stages and 0 s steps |
| `latency` | Latency object for the stage (corrected in rate stages) |

## Targets

`null` without `--targets`, else one object per target, in file order:

| Field | Meaning |
|---|---|
| `method`, `url` | As in the targets file |
| `requests` | Responses to this target |
| `errors` | `total`, `read`, `write`, `timeout`, `status`, `mismatch` for this target (connect errors belong to no target) |
| `latency` | Latency object, 1% resolution, corrected in rate mode; `null` past the 256 MB memory cap |

## Origins

`null` without `--targets`, else one object per origin, in order of first appearance: `origin` (`scheme://host:port`), `targets` (how many targets it has) and `connections` (how many connections serve it).

## Thresholds

Always present. `passed` is `true` when every threshold passed (or there were none). `results` has one object per threshold:

| Field | Meaning |
|---|---|
| `expr` | The threshold as given, e.g. `"p99<250ms"` |
| `pass` | `true` or `false` |
| `actual` | The measured value: µs for latency and `lag`, % for `achieved` and `errors<N%`, a plain number otherwise; `null` when there was no data (which fails) |
| `limit` | The limit, in the same unit as `actual` |

## Reading it

```bash
jq '{p99: .latency.p99, rps: .requests_per_sec, errors: .errors.total, achieved: .rate_achieved_pct}' result.json
```

The [GATF integration](../GATF.md#22---json-result-one-object-latencies-in-µs) maps these fields to GATF's `PerfSummary` keys.
