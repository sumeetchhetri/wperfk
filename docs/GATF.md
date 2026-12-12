---
title: GATF integration
sidebar_position: 7
description: wperfk as the load engine of GATF - the scope split, the integration contract, and the GATF-side work items.
---

# wperfk in GATF: scope split and integration contract

wperfk is GATF's default load engine (`perfConfig.type: wperfk`, run through `WrkTestCaseExecutor` behind the `PerfEngine` SPI). This document is for whoever builds the GATF side. It says what wperfk does and will do, what GATF does instead, and the exact interface between them.

The GATF facts here come from GATF `main` at ac67abf (24 Oct 2026) and the GATF Tier 2–8 board. The board marks Δ168–Δ170 done (16 Nov), but those changes are not on public `main` yet. **Check every "GATF today" statement against the latest GATF source before you build on it.**

## 1. The split

| | wperfk (the engine) | GATF (the platform) |
|---|---|---|
| Job | Generate HTTP load fast and measure it correctly, on every OS | Decide what to load, when, from where, and what the result means |
| Owns | Connections, HTTP/1.1 (pipelining), HTTP/2, HTTP/3, the open/closed load models, CO-corrected latency, histograms, exit-code thresholds, stages within one run, interval output | Scenarios and flows, environments and secrets, data matrices and feeders, stage plans across engines, SLO policy, live dashboards and metrics export, HTML reports, distributed and elastic workers, gRPC/GraphQL/WebSocket steps, schedules, notifications |
| Never does | User journeys, reports, orchestration, non-HTTP protocols, config files, proxies | Re-implement load generation or latency maths: use wperfk's numbers, and its histograms for anything merged |

Rule of thumb: a feature that needs the request loop (sockets, timing, protocol) goes in wperfk. A feature that needs to know about tests, runs, users or other machines goes in GATF.

## 2. What wperfk provides today (P0–P14)

### 2.1 Invocation

| GATF `PerformanceConfig` | wperfk flag | Notes |
|---|---|---|
| `connections` | `-c N` | ≥ threads |
| `threads` | `-t N` | Usually one per client core |
| `durationSeconds` | `-d Ns` | Or `-n N` (stop after N responses) |
| `rate` > 0 | `-R N` | Open loop, CO-corrected latency. Omit for closed loop. Also `N/1m`, `5/100ms` |
| `timeout` | `--timeout Ns` | Since P14, counts only requests in flight |
| `latency` | `--latency` | Text percentile table; also prints connect/TLS timing |
| `filePath` (Lua) | `-s file.lua` | wrk-compatible Lua API |
| `extras` | passed through | E.g. `--warmup 5s`, `--no-keepalive`, `--source-ip`, `-p 8` |
| request body / method / headers | `--body` / `--body-file`, `-m`, `-H` | No Lua needed |
| several requests | `--targets FILE` | vegeta format or `.har`; any number of origins since P21 |

Always add `--json`. The JSON goes to stdout; the human report moves to stderr.

### 2.2 `--json` result (one object; latencies in µs)

Fields GATF should read (full list in the wperfk README):

- **Run:** `version`, `mode` (`closed` / `rate`), `rate`, `threads`, `connections`, `runtime_us`, `stopped_by` (`duration`, `requests`, `bailout`, `signal`).
- **Volume:** `requests`, `requests_per_sec`, `bytes`, `bytes_per_sec`, `status_codes` (map).
- **Errors:** `errors.{total, connect, read, write, timeout, status, mismatch}`.
- **Latency:** `latency.{min, mean, stdev, max, p50, p75, p90, p99, p99_9, p99_99, p99_999}`. With `-R` this is CO-corrected. `latency_uncorrected` has the same keys, measured from when each request was actually sent.
- **Rate mode (P12):** `rate_achieved_pct`, `schedule_lag_max_us`, `rate_limited_by` (`none` / `connections` / `unknown`). All three are `null` in closed mode.
- **Connections (P14):** `reconnects`, `connections_opened`, `tls_handshakes`, `connect.{…}` and `tls.{…}`, in the same shape as `latency`.
- **Thresholds (P12):** `thresholds.{passed, results[{expr, pass, actual, limit}]}`.

Mapping to GATF's `PerfSummary` common keys:

| PerfSummary key | From wperfk `--json` |
|---|---|
| `tool` | `"wperfk"` |
| `total_requests` | `requests` |
| `rps` | `requests_per_sec` |
| `lat_avg_ms`, `lat_p50_ms`, `lat_p90_ms`, `lat_p99_ms`, `lat_max_ms` | `latency.mean`, `.p50`, `.p90`, `.p99`, `.max`, each ÷ 1000 |
| `transport_errors` | `errors.connect + read + write + timeout` |
| `non_2xx` | Sum of `status_codes` outside 200–399. `errors.status` counts ≥ 400 only, so use the map |

Keep the rest as wperfk's own keys: they are what lets GATF explain a result (`rate_limited_by`, `reconnects`, `latency_uncorrected`).

### 2.3 Exit codes

0 ok · 1 usage or setup error · 2 `--bailout` reached · 3 `--expect-*` mismatches · 4 a `--threshold` failed. When several apply, the lowest code wins. Treat 2–4 as test failures, not engine failures. The JSON is complete in every case except 1.

### 2.4 Thresholds (P12)

`--threshold 'p99<250ms,errors<0.1%' --threshold 'rps>=1k' --threshold 'achieved>=95%'`. Metrics: any `pN` (`p95`, `p99.9`), `mean`, `min`, `max`, `stdev`, `rps`, `requests`, `errors` (count or %), and with `-R`, `achieved` and `lag`. Time units are `us`, `ms` (the default) or `s`.

### 2.5 Distributed results (P5, P12, P14)

Each node runs with `--hist-out node.hist`. Then `wperfk merge [--json] [--threshold E]… *.hist` adds the HdrHistogram buckets, so merged percentiles are exact, not averaged. Merged JSON has the same shape, with `stopped_by: "merged"`. Old hist files merge with new ones: unknown lines are ignored and missing sections count as empty.

### 2.6 Live metrics (P6)

`--prometheus [HOST:]PORT` serves `/metrics` during the run:
- `wperfk_requests_total`, `wperfk_responses_total`, `wperfk_errors_total{type}`, `wperfk_bytes_total`
- `wperfk_connections`, `wperfk_running`, `wperfk_info`
- `wperfk_latency_seconds` (summary)

It is a pull endpoint only; pushing (OTLP, remote-write, InfluxDB) stays in GATF.

### 2.7 Versions

GATF should pin `v1.0.0`, which has everything in this document (P0–P28). An older pin (`v0.1-alpha` has only P0–P11: `--json`, `--hist-out`/`merge`, `--prometheus`, `--targets`/HAR) lacks the newer keys, so GATF should feature-detect: a missing JSON key means an older wperfk, so fall back to GATF's own logic.

## 3. Coming from wperfk (code to these; the final shape lands with the phase)

| Phase | wperfk feature | GATF uses it for | Draft contract |
|---|---|---|---|
| P16 ✅ | Microsecond send scheduling in `-R` mode | Trustworthy sub-millisecond latency SLOs (before P16, about 0.8 ms of corrected p50 was wperfk's own timer granularity, as in wrk2) | No interface change. Corrected latency counts only server-caused delay; client lateness is in `schedule_lag_max_us` and `rate_achieved_pct` |
| P17 ✅ | Pipelining for `--targets` and Lua `request()` | Pipelined replays of flows (Flow → load) | `-p N` works with any request source; the "-p ignored" warning goes away |
| P18 ✅ | `--stages` | Δ168 stage plans in one continuous run: no gaps, and no schedule reset between stages | `--stages 30s:100,2m:5000,0s:8000,1m:8000,30s:0`: each stage ramps linearly from the previous target (0 first) over its duration; `0s` = step; `c` suffix = connections (closed loop). Replaces `-R`/`-d`, no `--warmup`. `--json` `stages[]`: `duration_s, from, to, unit, requests, achieved_pct, latency{…}` |
| P19 ✅ | Per-interval output | Δ170/171 live view and exporters, with exact maths | `--interval-out FILE` (or `-` for stderr), `--interval T` (default 1s, ≥ 100ms): one JSON line per interval, written as it ends: `interval` (index from the run origin, after `--warmup`), `start_us`, `end_us`, `nodes`, `stage` (or `null`), `requests`, `bytes`, `errors{…}`, `status_codes{…}`, `latency{min…p99_999, hist{lowest, highest, sigfigs, count, counts[[index, count]…]}}`, and in rate mode `latency_uncorrected` in the same shape. `wperfk merge --intervals a.jsonl b.jsonl` adds lines with the same index (same format, `nodes` = lines merged) |
| P20 ✅ | Per-target stats | Per-endpoint SLOs (Δ169 "per endpoint") and reports | `--json` `targets[]` (`null` without `--targets`), in file order: `method`, `url`, `requests`, `errors.{total, read, write, timeout, status, mismatch}`, `latency.{…}` (same keys as `latency`, CO-corrected with `-R`, 1% resolution; `null` for targets past a 256 MB histogram cap). Not in `--hist-out`/`merge` |
| P21 ✅ | Several origins per targets file | Flows that touch API, auth and CDN hosts | No new flag: a targets file may mix origins (http and https). Each connection serves one origin; connections are split by targets per origin (≥ 1 each, so `-c` ≥ origins). `--resolve` is repeatable (one per host:port). `--json` `origins[{origin, targets, connections}]` (`null` without `--targets`). `--unix-socket` allows one origin |
| P22 ✅ | HTTP/2 (h2, h2c) | APIs behind ALB, Envoy or a CDN; gRPC load (see 4.8) | `--http2` (https, ALPN `h2`; no h2 from the server = exit 1, no fallback) / `--h2c` (http, prior knowledge); `-p N` = max concurrent streams per connection (default 1, capped by the server's SETTINGS). Every request source works. `--json`: `protocol` (`http/1.1`, `h2`, `h2c`), `errors.reset` (streams reset by the server); GOAWAY = `reconnects`. Lua `response()` headers are lowercase and include trailers |
| P23 ✅ | HTTP/3 | CDN / edge endpoints | `--http3` (https only), same streams (`-p`), request sources and JSON as `--http2`, with `protocol` `h3`; `connect`/`tls` both hold the QUIC handshake. Only in builds with OpenSSL ≥ 3.5 (every release binary except FreeBSD's is checked); `wperfk -v` line 2 lists the protocols, and `--http3` exits 1 where it is missing, so GATF can probe before it schedules an h3 run |
| P24 ✅ | Performance pass | Cheaper load generation per worker; same-host runs that measure the server, not the client's wakeups | No interface change to results. New `--busy-poll <T>` (e.g. `20us`; off by default): pass it through `extras` for same-host closed-loop tests, with no more threads than free cores (it keeps each thread's core busy) |
| P26 ✅ | One schedule for plain `-R` | Constant-rate runs that reach their rate at once and whose results add up | No interface change. Plain `-R` is evenly spaced from the first request with all connections open at once (no 5 ms stagger), and keeps the whole run: no 10 s calibration, so `latency`, counts and interval lines agree. Use `--warmup` for a start-up period. A `-c` not divisible by `-t` now opens every connection |

## 4. GATF work items

Each item: what GATF does, how it uses wperfk, and how to check it's done.

### 4.1 Read `--json`, not the wrk text (prerequisite for everything below)
- **GATF today (ac67abf):** `WrkTestCaseExecutor.parse_wrk_output` regex-parses the text report for wrk, wrk2 and wperfk alike. Everything wperfk adds is lost: thresholds, rate diagnosis, the error split, connection stats, uncorrected latency.
- **Do:** for `type: wperfk`, pass `--json`, parse stdout, and fill the common keys with the §2.2 mapping. Keep the text parser for wrk and wrk2. Board Δ168 lists this as done, so check whether it's merged first.
- **Done when:** a wperfk result map has every `PerfSummary` key, plus `rate_limited_by`, `reconnects` and `latency_uncorrected`; and a threshold failure (exit 4) is reported as a failed check, not an engine crash.

### 4.2 Stage plans (Δ168)
- **With wperfk from P18:** translate the stage plan to one `--stages` argument (GATF's ramp/constant/spike/step map to ramp stages, equal-target stages, and `0s` steps) and read `stages[]`. A spike is `0s:PEAK,30s:PEAK,0s:BASE`.
- **Older wperfk** (or other engines): one run per stage. Each run restarts its schedule and connections, so report each stage separately, and don't merge their latencies as one continuous run.
- From P26, plain `-R` and `--stages` share one schedule and neither drops any part of the run (wrk2's 10-second calibration is gone; use `--warmup` to exclude a start-up period). Earlier versions dropped the first 10 s of latency from plain `-R` runs longer than 10 s.
- **Done when:** ramp → constant → spike runs within 10% of the target rate (Δ168's own acceptance), with `rate_achieved_pct` ≥ 95 in each constant stage.

### 4.3 SLO thresholds (Δ169)
- **Single node:** translate GATF thresholds into `--threshold` arguments and use exit code 4 and `thresholds.results` as the breach report. Percentiles, error rate and minimum throughput map one-to-one.
- **Distributed:** evaluate with `wperfk merge --threshold …` on the collected hist files. Never average per-node percentiles.
- **Per endpoint (P20):** run all endpoints in one `--targets` file and evaluate GATF's per-endpoint SLOs on `targets[i]` (index = the target's position in the file you wrote; `method` and `url` identify it too). `--threshold` stays global. Per-target stats are not in hist files, so for distributed runs evaluate per endpoint on each node's JSON, or run one wperfk per endpoint and merge those.
- **Abort early:** GATF-side. wperfk's `--bailout N` stops on an error count; a latency-based abort is GATF policy over the P19 interval stream.

### 4.4 Live metrics export and live view (Δ170, Δ171)
- **Until P19:** scrape `--prometheus` (§2.6) every second and convert it to OTLP, remote-write or Influx. The summary quantiles there are approximate.
- **After P19:** run each worker with `--interval-out worker-i.jsonl` (or `-` and read stderr) and tail the lines; each line arrives within ~50 ms of its interval's end. Merge the workers' lines per `interval` index: add `requests`, `bytes`, `errors`, `status_codes` and the `hist.counts` pairs (same index → add counts), then read percentiles from the summed buckets; or run `wperfk merge --intervals` on the collected files. Never average the per-line percentiles. Export rates as `requests / (end_us - start_us)`; the timestamps are relative to the run origin, so stamp them with the worker's start time (or the line's arrival).
- Every line is written, empty ones too, so a missing index means a worker fell behind or died. The last line is partial (`end_us` is the run's end).
- Sums are exact: the lines' counts add up to the run's `--json` totals and their histograms to its latency histogram. (Before P26, a plain `-R` run longer than 10 s dropped its first 10 s from the final histogram but not from the lines.)
- **Done when:** the exported totals equal the final `--json` totals (Δ170's acceptance). wperfk's smoke test checks this for counts, errors, status codes and both histograms.

### 4.5 Distributed and elastic workers (G13, Δ172)
- Each worker (host, Docker or Kubernetes Job) runs the same wperfk command, with `-R total/N` in rate mode, plus `--json --hist-out worker-i.hist`.
- Start them together. wperfk starts sending as soon as it's launched, so start skew counts against the run. Keep it small relative to `-d`, and use `--warmup` to cover it.
- Collect the hist files and run `wperfk merge --json [--threshold …]`. The merged JSON is the run's result.
- **Done when:** merged `requests` equals the sum across workers and merged `latency.max` equals the largest worker max (wperfk's smoke test checks both for 2 nodes). Merged percentiles are those of the pooled samples by construction, since `merge` adds histogram buckets; check one by hand when you build it.

### 4.6 HTML reports (G12)
- Build them in GATF's reporting from `--json` (summary), the hist files (the full percentile spectrum, in the `wperfk-hist 1` text format: `hist <name> <lowest> <highest> <sigfigs> <counts_len>`, then `index count` lines, then `end`) and, after P19, the interval lines (latency over time).
- Show `latency` and `latency_uncorrected` side by side in rate mode: the gap between them is what coordinated omission would have hidden.

### 4.7 Data feeders and matrices (G8, Δ173–175)
- GATF expands the data into requests and writes a `--targets` file: vegeta format, one block per request, with `@file` bodies. wperfk sends the targets round-robin per thread. Since P21 one file may span origins (API, auth, CDN): each connection serves one origin, and connections are split by the number of targets per origin, so to weight an origin, give it more targets (repeat blocks). Pass `--resolve host:port:addr` once per host that needs it.
- For per-virtual-user state (a token per user), generate a Lua script with the data embedded, or one targets file per worker. wperfk will not get a shared feeder.
- Secrets: write them only into the per-run temp file, and redact them in anything GATF stores. wperfk never echoes request bodies.

### 4.8 gRPC, GraphQL, WebSocket, SSE (G14, G15, Δ164–166)
- These are GATF steps. GraphQL is plain HTTP POST, so it can be load-tested with wperfk today (`--targets` or `--body-file`).
- gRPC (unary) load since P22: GATF does the gRPC framing, wperfk sends bytes. Each request body is one gRPC message: a 1-byte compressed flag (0), a 4-byte big-endian length, then the protobuf bytes; write it to a `--body-file` (or build it in Lua `request()` / one per target with `--targets`). Send it with `--http2` (or `--h2c`), `-m POST`, the method path (`/pkg.Service/Method`), `-H 'content-type: application/grpc'` and `-H 'te: trailers'`. gRPC errors arrive as HTTP 200 with a `grpc-status` trailer, so check `headers["grpc-status"] == "0"` in Lua `response()` (wperfk's `--expect-status` only sees the HTTP status). Streaming RPCs are out of scope. gRPC over HTTP/3 is not standardised: use `--http2`.
- WebSocket and SSE load stay with GATF or a dedicated tool; wperfk won't add them.

### 4.9 Reproducibility and config (G16)
- The GATF test case is the config. Store, with every result: the exact wperfk argv, `version` from the JSON, the targets/Lua files' SHA-256, and the client OS/arch.

### 4.10 Proxies, redirects, compression (G18)
- Resolve redirects in GATF and load the final URL. A load test should not measure redirect hops by accident.
- Compression: send `-H 'Accept-Encoding: gzip'` to test compressed responses. wperfk counts bytes on the wire and does not decompress.
- Proxies: run the load generator where it can reach the target directly. Proxy support is out of scope for wperfk.

### 4.11 Provisioning (`PerfToolProvisioner`)
- Bump the pin to the first release with P12–P14, then the later phases as they ship. Keep the SHA-256 check and the vegeta fallback.
- Prefer wperfk over the Docker wrk/wrk2 route on macOS and Windows: wperfk runs natively there, so Docker Desktop's VM no longer distorts the numbers.

## 5. Things to tell users in GATF's docs
- Use `rate` (open loop) for latency SLOs. Closed loop measures what the client could do, and hides queueing (coordinated omission).
- If `rate_limited_by` is `connections`, the test was limited by the client, not the server. Raise `connections`.
- Compare numbers within one engine. wperfk, vegeta and autocannon measure differently.
- When the load generator runs on the same host as the server (a laptop, one CI runner), the client's sleeps cost the server CPU and lower its req/s. Use `--busy-poll 20us` there (P24), or put the generator on another machine. Over a real network it makes no difference to the server.
- With wperfk before P16 (and with wrk2), sub-millisecond latencies in `rate` mode are inflated by up to ~1 ms of the tool's own timer granularity. From P16 they are not, but check `rate_achieved_pct` and `schedule_lag_max_us`: a client that falls behind its schedule shows there, not in the latency.
