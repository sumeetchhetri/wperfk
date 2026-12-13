<img src="website/static/img/brand/wperfk-mark.svg" alt="" width="72" height="72">

# wperfk

[![ci](https://github.com/sumeetchhetri/wperfk/actions/workflows/ci.yml/badge.svg)](https://github.com/sumeetchhetri/wperfk/actions/workflows/ci.yml)

A modern HTTP benchmarking tool with Lua scripting that runs on Linux, macOS (Apple Silicon and Intel), Windows and FreeBSD. Prebuilt static binaries are published for every release.

wperfk brings together the best of the four tools most engineers reach for:

- **[wrk](https://github.com/wg/wrk)**: closed-loop, maximum-throughput load from a tiny C binary.
- **[wrk2](https://github.com/giltene/wrk2)**: constant-rate load with coordinated-omission-corrected latency.
- **[autocannon](https://github.com/mcollina/autocannon)**: pipelining, fixed request counts, warmup, bailout, rich result output.
- **[vegeta](https://github.com/tsenart/vegeta)**: target files, flexible rates, portable results that merge across machines.

Existing wrk/wrk2 Lua scripts run unmodified.

**Documentation: [sumeetchhetri.github.io/wperfk](https://sumeetchhetri.github.io/wperfk/)**: getting started, concepts, how-to guides and the full reference, also readable here in [`docs/`](docs/intro.md).

> **Status: 1.0, the first stable release.** The first roadmap (P0–P11) is complete: wrk and wrk2 modes in one binary, the combined Lua API, autocannon/vegeta-style options, `--json` for [GATF](https://github.com/sumeetchhetri/gatf), native Windows builds, package managers, HAR import, Prometheus and llhttp. The second (P12–P28) closed the gaps found by comparing wperfk with k6, oha and others. See the [roadmap](#roadmap).

## Why this exists

wrk and wrk2 are the best-engineered load generators around: small, multi-threaded C with no GC pauses skewing the numbers. But you can't use them on half the machines engineers actually have.

| Problem | wrk | wrk2 |
|---|---|---|
| Windows | ✗ POSIX-only | ✗ POSIX-only |
| Apple Silicon | Homebrew only | ✗ fails: LuaJIT 2.0.3 has no arm64 macOS support, `<x86intrin.h>`, x86-only `-pagezero_size`, Intel-only OpenSSL path |
| Prebuilt binaries | ✗ | ✗ |
| Constant-rate mode | ✗ | ✓ (mandatory) |
| Max-throughput mode | ✓ | ✗ |
| Maintained | last commit 2021 | last commit 2019 |

The runtime-based tools fill some gaps but bring their own ceilings:

- **autocannon** is single-threaded JavaScript per worker. Its own docs say it becomes CPU-bound and recommend wrk2 when that happens.
- **vegeta** is Go with a goroutine-per-request model and a GC. It is excellent for rate-based attacks, but has no scripting beyond static target lists.

So teams keep several tools and a Linux VM just to run one load test. wperfk aims to be **one binary, every mode, every OS**, keeping wrk's C engine and scripting while adopting the ergonomics that made autocannon and vegeta popular.

## Why not "wrk3"? (licence note)

In February 2015 wrk moved from Apache 2.0 to a **Modified Apache 2.0 License (v2.0.1)** (commit `db6da47`). The modification adds clause 4(e):

> If the Derivative Work includes substantial changes to features or functionality of the Work, then you must remove the name of the Work, and any derivation thereof, from all copies that you distribute…

A merged wrk + wrk2 is a substantial change, so any "wrk"-derived name would conflict with that clause if built on post-2015 wrk code. So:

- wperfk is **based on wrk2**, which is licensed under plain **Apache License 2.0**, and keeps its full git history.
- Features added to wrk after the licence change (`delay()`, callable `stats(p)`, etc.) are **re-implemented independently**, not copied.
- autocannon and vegeta (both MIT) inspire features only; no code is taken from either.
- The Lua global `wrk` (e.g. `wrk.method`, `wrk.format()`) is retained from wrk2's Apache 2.0 code for script compatibility.
- wperfk is licensed under **Apache License 2.0**. Upstream notices are preserved in [NOTICE](NOTICE).

This is our reading of the licences, not legal advice. If any upstream author sees it differently, please open an issue.

## Learnings adopted

### From autocannon

| Idea | wperfk feature | Phase |
|---|---|---|
| Native HTTP pipelining is its main throughput edge | `-p/--pipeline N` (no Lua script needed) | P1 |
| Stop after N requests, not N seconds | `-n/--requests N` | P1 |
| Warmup before sampling | `--warmup <T>` (warmup traffic excluded from stats) | P1 |
| Abort a broken run early | `--bailout N` errors | P1 |
| Per-status-code counts | `--status-codes` | P1 |
| Response validation | `--expect-status`, `--expect-body` → mismatch counter | P5 |
| Machine-readable results | `--json` | P5 |
| Live progress | `--progress` to stderr (stdout stays clean for JSON) | P5 |
| mTLS and SNI | `--cert`, `--key`, `--cacert`, `--sni`, `--verify` | P5 |
| Unix socket targets | `--unix-socket PATH` (Windows 10 1803+ AF_UNIX builds but is untested; not named pipes) | P6 |
| Request sequences with state (login → token) | Lua `request()`/`response()`; example `scripts/login-token.lua` | P5 |
| Unique IDs in bodies | Example `scripts/unique-id.lua` (no new flag) | P5 |
| HAR import | `--targets file.har`: no separate converter step | P6 |

### From vegeta

| Idea | wperfk feature | Phase |
|---|---|---|
| Flexible rate units (`50/1s`, `3000/1m`) | `-R 50/1s` in addition to plain req/s | P1 |
| Target files, no scripting required | `--targets FILE` (vegeta-compatible HTTP format), round-robin | P5 |
| Portable results that merge across machines | `--hist-out FILE` + `wperfk merge a b c` (exact HdrHistogram merge for distributed runs) | P5 |
| Live reporting interval | `--progress <T>` | P5 |
| DNS overrides | `--resolve host:port:addr` (curl-style) | P5 |
| Prometheus exporter | `--prometheus [HOST:]PORT` | P6 |

### From k6

| Idea | wperfk feature | Phase |
|---|---|---|
| Thresholds that fail the CI job | `--threshold 'p99<250ms'` (repeatable), exit code 4; also on `wperfk merge` | P12 |
| `dropped_iterations`: say when the target rate wasn't reached | `Rate:` line with achieved %, max schedule lag, and the likely cause | P12 |
| Time-series results output | `--interval-out FILE`: one JSON line per interval, with exact histograms that merge across nodes | P19 |

### Deliberately not adopted

- **Per-request result logs** (vegeta's gob/CSV stream): these cost memory and I/O at high rates. We keep HdrHistograms, which are fixed-size and exactly mergeable.
- **Programmatic JS/Go library APIs:** out of scope. Lua is our extension point.

## Design

**Two load models, one tool**

| Invocation | Model |
|---|---|
| `wperfk -t4 -c100 -d30s URL` | Closed loop, max throughput (wrk semantics) |
| `wperfk -t4 -c100 -d30s -R 20000 URL` | Open loop, constant rate, coordinated-omission-corrected latency (wrk2 semantics) |

- HdrHistogram is used in both models.
- The output header names the active model, because closed-loop latency is **not** CO-corrected and must not be compared with `-R` results.
- All timing moves to a monotonic clock.
- **`-R` schedules sends to about 0.1 ms** (wrk2 rounds to whole milliseconds and adds 0.5 ms). Linux ≥ 5.11 waits with `epoll_pwait2` and no timer slack; macOS and FreeBSD use kqueue's nanosecond timeouts. Windows and older Linux wait in whole milliseconds and poll the last 0.1 ms (Windows timer resolution is raised to 1 ms). `WPERFK_NO_EPOLL_PWAIT2=1` forces that path on Linux for testing. Sends due within 0.1 ms of each other share one wakeup: at 20k req/s per thread this costs about 25% more CPU than wrk2, in exchange for schedules ten times tighter.
- **Corrected latency counts the server's delays, not wperfk's.** A request starts at its scheduled time when the server made it late (the connection was still waiting for the previous response, or still connecting). When the connection was free on time, it starts at the actual send, so the client's own lateness (timer granularity, a busy CPU) is never reported as server latency. That lateness shows up in `schedule_lag_max_us` and `rate_achieved_pct` instead.

**Lua API**: the union of wrk and wrk2, with no changes to existing hooks:
`setup`, `init`, `request`, `response`, `delay`, `done`, `wrk.format`, `wrk.lookup`, `wrk.connect`, `wrk.time_us`, `thread:get/set/stop`, `stats(p)`.

**Portability**

| Layer | POSIX | Windows |
|---|---|---|
| Event loop | redis `ae`: epoll / kqueue / evport | `ae` + [wepoll](https://github.com/piscisaureus/wepoll) backend |
| Sockets | native | Winsock shim + fd-index table |
| Lua | LuaJIT 2.1 (pinned submodule) | same |
| TLS | OpenSSL 3.x | same, static |

## Install

From 1.0:

```sh
# macOS and Linux (Homebrew)
brew tap sumeetchhetri/wperfk https://github.com/sumeetchhetri/wperfk
brew install wperfk

# Windows (Scoop)
scoop bucket add wperfk https://github.com/sumeetchhetri/wperfk
scoop install wperfk

# Windows (winget), once the package is accepted into winget-pkgs
winget install SumeetChhetri.wperfk
```

Or download an archive from [Releases](https://github.com/sumeetchhetri/wperfk/releases); every binary is a single static file.

Maintainers: each stable tag regenerates `Formula/`, `bucket/` and `winget/` with `tools/gen-packages.sh` and commits them to `main`. For winget, submit `winget/*.yaml` to [microsoft/winget-pkgs](https://github.com/microsoft/winget-pkgs) once by hand (under `manifests/s/SumeetChhetri/wperfk/<version>/`). After that, a `WINGET_TOKEN` repository secret (a classic PAT with `public_repo`) lets the release open the update PRs.

## Usage

```
wperfk -t4 -c100 -d30s --latency https://host/path            # closed loop (wrk)
wperfk -t4 -c100 -d30s -R 2000 --latency https://host/path    # constant rate (wrk2)
wperfk -t2 -c10 -d10s -m POST --body-file req.json \
       -H "Content-Type: application/json" --json https://host/api
```

| Option | Meaning |
|---|---|
| `-t -c -d -s -H -L/--latency -U -B --timeout` | Same as wrk / wrk2 |
| `-R, --rate <N>` | Constant rate: `2000`, `50/1s`, `3000/1m`, `5/100ms` (≥ 1 req/s). Omit for closed-loop max throughput |
| `-p, --pipeline <N>` | Pipeline N requests per connection, written in one go: works with a static request, `--targets` (N consecutive targets per batch) and a Lua `request()` (called N times per batch). A `request()` that already returns several requests (like `scripts/pipeline.lua`) keeps its own batch, and `-p` is ignored with a warning. With HTTP/2: up to N concurrent streams per connection (default 1) |
| `--http2` | HTTP/2 over TLS (`https://` URLs), negotiated with ALPN `h2`. A server that does not select `h2` stops the run with exit code 1 (no fallback to HTTP/1.1) |
| `--h2c` | Cleartext HTTP/2 with prior knowledge (`http://` URLs, also with `--unix-socket`) |
| `--http3` | HTTP/3 over QUIC (`https://` URLs). Only in builds with HTTP/3 (`wperfk -v` prints the protocols); others exit with code 1 |
| `--busy-poll <T>` | Before the event loop sleeps, poll for up to T (`20us`; a bare number is µs; at most `10ms`), never past the next send timer. Costs client CPU (a thread keeps its core busy); for same-host benchmarks, see below |
| `--no-keepalive` | Open a new connection for every request (sends `Connection: close` unless you set `Connection`). Not with `-p` |
| `--source-ip <IPs>` | Bind new connections to these local addresses, round-robin, comma-separated. Each connection uses one of the target's address family. On Linux, `IP_BIND_ADDRESS_NO_PORT` lets one address carry more than 64k connections |
| `-n, --requests <N>` | Stop after exactly N responses. Without `-d`, there is no time limit |
| `--warmup <T>` | Send traffic for T first, and exclude it from every result |
| `--bailout <N>` | Stop after N errors, with exit code 2 |
| `-m, --method <M>` | HTTP method |
| `--body <S>`, `--body-file <F>` | Request body (binary-safe from file) |
| `--json` | JSON summary on stdout. All other output, including Lua `print`, goes to stderr |
| `--progress <T>` | Live progress on stderr every T: requests, req/s, errors |
| `--targets <F>` | Send requests from a target file round-robin, with stats per target (see below). The URL argument becomes optional |
| `--status-codes` | Print the number of responses per status code |
| `--expect-status <L>` | Allowed status codes, e.g. `200,204` or `2xx,304`. Others count as mismatches |
| `--expect-body <S>` | Response body must contain S. Others count as mismatches |
| `--hist-out <F>` | Save the latency histograms and totals, for `wperfk merge` |
| `--interval-out <F>` | Write one JSON line per interval to F (`-` for stderr) while the run goes on (see below) |
| `--interval <T>` | Interval for `--interval-out`: `500ms`, `1s` (default), `5s`, `1m`; at least 100 ms |
| `--verify` | Verify the server certificate and host name (off by default, as in wrk) |
| `--cacert <F>` | CA bundle for `--verify`; implies `--verify` |
| `--cert <F>`, `--key <F>` | Client certificate and key (PEM) for mutual TLS |
| `--sni <S>` | TLS server name for SNI and verification (default: URL host) |
| `--resolve <H:P:A>` | Connect to address A for host H port P, keeping H for Host, SNI and verification (curl syntax). Repeatable, e.g. one per `--targets` origin |
| `--unix-socket <P>` | Connect to a Unix socket; the URL still sets Host, path and scheme (like curl) |
| `--prometheus <[H:]P>` | Serve live metrics at `/metrics` (default host 127.0.0.1) |
| `--threshold <E>` | Pass/fail criterion, repeatable or comma-separated. Any failure gives exit code 4 (see below) |
| `--stages <S>` | Load shape in one continuous run (see below). Replaces `-R` and `-d`; not with `--warmup` |

CLI `-m/--body/-H` set defaults. A `-s` script can still override them.

**Exit codes:** 0 success, 1 usage or setup error, 2 `--bailout` reached, 3 `--expect-*` mismatches, 4 a `--threshold` failed. When several apply, the lowest code wins.

**Thresholds** are checked on the final results, after `--warmup`. `METRIC OP VALUE`, with `OP` one of `<` `<=` `>` `>=`:

| Metric | Value |
|---|---|
| `p50`, `p99`, `p99.9` (or `p99_9`), any `pN`; `mean`, `min`, `max`, `stdev` | Latency: `us`, `ms` (default) or `s`. In `-R` mode this is the CO-corrected latency |
| `rps`, `requests` | Number, optional `k` / `M` |
| `errors` | A count (`errors<10`), or a percentage of requests plus socket errors (`errors<0.1%`) |
| `achieved` | `-R` only: completed requests as a % of those the rate scheduled |
| `lag` | `-R` only: the furthest any request was sent behind its schedule (time units as latency) |

```sh
wperfk -t4 -c200 -d60s -R 5000 --threshold 'p99<250ms,errors<0.1%' --threshold 'achieved>=95%' URL
wperfk merge --threshold 'p99.9<1s' node*.hist   # the same check on a distributed run
```

A metric with no data (for example latency when nothing completed) fails its threshold.

**Stages.** `--stages 30s:1000,2m:1000,0s:5000,1m:5000,30s:0` runs one stage after another; each ramps linearly from the previous target (0 before the first) to its own over its duration, and a `0s` stage is an instant step. Targets are req/s (open loop, CO-corrected); with a `c` suffix (`1m:200c`) they are connections (closed loop: connections open and close along the ramp, a closing one finishing its request in flight). In rate stages every request has an exact place on the curve: connection j's k-th request is the run's (k·C + j)-th, due where the integral of the rate reaches it, so the stage request counts match the curve and the connections stay evenly spread. The report adds a table, and `--json` a `stages` array, with each stage's requests, achieved % (rate stages) and corrected latency; a response belongs to the stage in which it completed. `achieved` and `rate_limited_by` use the requests the curve scheduled. Per-stage stats are not carried through `--hist-out` / `merge` (the totals are).

**One schedule, no calibration.** In rate mode every request has one place in one schedule (connection j's k-th request is the run's (k·C + j)-th), so requests are evenly spaced from the first second, and all connections open at once. Results cover the whole run; `--warmup` excludes a start-up period. (wrk2, and wperfk before P26, opened a thread's connections 5 ms apart and dropped the first 10 s of latency in runs longer than that.)

**Target rate.** In `-R` mode the report adds a `Rate:` line: the share of scheduled requests that completed, and the worst schedule lag. Below 95% it adds a warning with the likely cause. If the measured response time means the connections can't carry the rate (one request, or one `-p` batch, in flight per connection), it says so and suggests a `-c` value. Otherwise the server, or this machine's CPU, couldn't keep up. Either way the latency includes the time requests waited behind the schedule.

**Targets file** (vegeta's HTTP format, or a HAR file). Targets are separated by a blank line, lines starting with `#` are comments, and `@file` sets the body. `-H` headers and `--body` apply to every target unless it sets its own:

```
GET https://api.example.com/users
Authorization: Bearer abc

POST https://api.example.com/users
Content-Type: application/json
@user.json
```

A HAR file (browser devtools, "Save all as HAR") works as a targets file directly. Every http(s) request in it is replayed round-robin with its method, headers and body; other entries (e.g. `wss://`) are skipped and reported.

**Several origins.** Targets may be on any number of origins (scheme, host, port; http and https mixed). Each connection serves one origin and cycles through that origin's targets. Connections are split in proportion to the number of targets per origin (largest remainder, at least one each, so `-c` must be at least the number of origins) and interleaved across threads. This keeps the request mix of a single-origin file: in `-R` mode each origin gets exactly its connections' share of the rate, so every target is sent about equally often; in closed loop a slower origin completes fewer requests than its share. A `--stages` connection ramp opens them in that interleaved order, so while fewer connections are open than there are origins, some origins get none. Each origin is resolved on its own (`--resolve` applies per host and port, and is repeatable) and gets its own Host header (the URL's origin keeps the URL's or `-H` Host) and TLS server name (`--sni` applies to the URL's origin only). `--source-ip` applies to every origin; `--unix-socket` allows one origin. The report prints the origins and their connections; `--json` has them in `origins`.

**Per-target stats.** Each thread sends its targets round-robin (`-p N`: N consecutive targets per batch) and attributes every response to its target: requests, errors (status ≥ 400, `--expect-*` mismatches, and read/write/timeout errors of a request in flight; connect errors belong to no target) and latency (corrected in `-R` mode). `--json` has them in `targets`, and `--latency` prints a table (the first 50 targets). Per-target histograms have 2 significant digits (1% resolution), ~31 KB per target per thread, kept only with `--json` or `--latency`, and capped at 256 MB in total: beyond that the later targets get `"latency":null` and a warning. Thresholds stay global. Per-target stats are not carried through `--hist-out` / `merge`.

**Prometheus:** `--prometheus 0.0.0.0:9100` exposes `wperfk_requests_total`, `wperfk_bytes_total`, `wperfk_errors_total{type}`, `wperfk_responses_total{code}`, the `wperfk_latency_seconds` summary (p50, p90, p99, p99.9), `wperfk_running` and run info. Values are read live without locks, so they are approximate while the run is in progress, and counters restart when `--warmup` ends. The endpoint stops with the process, so scrape more often than the run lasts.

**Distributed runs:** run wperfk on several machines with `--hist-out node1.hist` etc., then combine them. Percentiles are merged exactly from the histogram buckets, not averaged:

```sh
wperfk merge node1.hist node2.hist node3.hist          # text report
wperfk merge --json node*.hist > combined.json
wperfk merge --intervals node*.jsonl > combined.jsonl  # --interval-out lines, per interval
```

**Interval output:** `--interval-out run.jsonl` writes one line per interval as each one ends; the last, partial one when the run ends. Intervals start at the run origin (the end of `--warmup`), so lines from several nodes with the same `interval` cover the same period, and `wperfk merge --intervals node*.jsonl > run.jsonl` adds them up per index into lines of the same format. A response belongs to the interval in which it completed. The lines add up exactly to the run's totals and its latency histogram.

```json
{"interval":3,"start_us":3000000,"end_us":4000000,"nodes":1,"stage":null,
 "requests":9950,"bytes":1691500,"errors":{"total":0,"connect":0,…},"status_codes":{"200":9950},
 "latency":{"min":…,"max":…,"mean":…,"stdev":…,"p50":…,…,"p99_999":…,
            "hist":{"lowest":1,"highest":86400000000,"sigfigs":3,"count":9950,"counts":[[45,5],[46,11],…]}},
 "latency_uncorrected":{…}}
```

`start_us`/`end_us` are µs since the run origin. `errors` and `status_codes` are as in `--json`, for this interval. `stage` is the `--stages` stage running at `start_us` (0-based; an interval can span a stage change), else `null`. `latency` is CO-corrected in rate mode; `latency_uncorrected` is present only in rate mode. `hist.counts` are the HdrHistogram bucket counts as sparse `[index, count]` pairs, with the parameters of the `wperfk-hist 1` file format: add counts with the same index to merge, then read percentiles from the sum (HdrHistogram C and Java use the same index layout for these parameters). `nodes` is the number of lines merged into this one. Keys may appear in any order and unknown keys are ignored, so readers should ignore keys they don't know too.

**TLS notes:** `--verify` without `--cacert` uses the system CA bundle on Linux, macOS and FreeBSD, and the Windows certificate store on Windows. With TLS 1.3, a server that rejects the client certificate does so after the handshake, so it shows up as read errors rather than connect errors.

**HTTP/2 notes:** one nghttp2 session per connection. `-p N` keeps up to N streams in flight per connection, fewer if the server's `SETTINGS_MAX_CONCURRENT_STREAMS` is lower (one stream until the server's SETTINGS arrive). Every stream is one request with its own latency, status code and expectations; in `-R` mode a connection's k-th request is due at k/rate, and corrected latency follows the same rule as HTTP/1.1, per stream (a stream starts at its schedule when all streams were busy then). `-B` has no effect. Requests from every source (static, Lua `request()`, `--targets`) are converted from HTTP/1.1 text: `Host` becomes `:authority`, header names are lowercased, and `Connection`, `Keep-Alive`, `Proxy-Connection`, `Transfer-Encoding`, `Upgrade`, `HTTP2-Settings` and `TE` (except `TE: trailers`) are dropped; upgrade and `CONNECT` requests are rejected. Lua `response()` gets lowercase header names, trailers included (e.g. `grpc-status`). A `GOAWAY` finishes the streams the server accepted, then reconnects: a reconnect, not an error (one with an error code also counts a read error); streams above its last stream id are sent again. A stream the server resets (`RST_STREAM`) counts in `errors.reset`. `--no-keepalive` sends one request per connection. `bytes` counts HTTP/2 frames as read (after TLS).

**Same-host benchmarks (`--busy-poll`):** when client and server share a machine, each response the server writes to a client thread that is asleep in the event loop also pays for waking that thread on another CPU, and on a VM that wakeup is a hypervisor exit. A client that sleeps less therefore gets more requests per second out of the same server: that is most of the difference between oha and wrk on one host. `--busy-poll 20us` keeps the client from sleeping between responses: on a 2-vCPU VM with a one-core server it raised closed-loop throughput from ~52k to 72–96k req/s (wrk ~46–58k, oha ~60–79k), at about 30–50% more client CPU per request. Over a real network the server never pays for the client's wakeups, so there it buys little. It applies to every thread, so use it only with no more threads than free cores. It is off by default; in `-R` mode it also lowers the latency floor a little, for a lot more CPU.

**HTTP/3 notes:** QUIC (ngtcp2, TLS by OpenSSL ≥ 3.5) and HTTP/3 (nghttp3), one connected UDP socket per connection in the same event loop; everything in the HTTP/2 notes applies (streams, request conversion, `response()`, `errors.reset`, GOAWAY). `-p N` is capped by the streams the server allows (`MAX_STREAMS`). A response's latency ends when its last byte arrives. `connect` and `tls` both record the QUIC handshake (one exchange); a failed or timed-out handshake (10 s) is a connect error, as is a server that does not accept `h3`. The server closing the connection cleanly (or its idle timeout, with nothing in flight) is a reconnect. `bytes` counts UDP payloads (QUIC packets). No 0-RTT, connection migration or ECN; packets are at most 1452 bytes.

**`--json` output** (one object, latencies in µs):

```json
{"tool":"wperfk","version":"1.0","url":"http://…","mode":"rate","rate":100,
 "threads":2,"connections":4,"duration_s":2,"runtime_us":2001234,
 "pipeline":1,"warmup_s":0,"requests_limit":0,"bailout":0,"stopped_by":"duration","protocol":"http/1.1",
 "requests":202,"bytes":34436,"requests_per_sec":100.94,"bytes_per_sec":17207.8,
 "rate_achieved_pct":100.94,"schedule_lag_max_us":1830,"rate_limited_by":"none",
 "errors":{"total":0,"connect":0,"read":0,"write":0,"timeout":0,"status":0,"mismatch":0,"reset":0},
 "status_codes":{"200":202},"latency_unit":"us",
 "latency":{"min":…,"max":…,"mean":…,"stdev":…,"p50":…,"p75":…,"p90":…,"p99":…,"p99_9":…,"p99_99":…,"p99_999":…},
 "latency_uncorrected":{…},
 "reconnects":0,"connections_opened":4,"tls_handshakes":0,
 "connect":{"min":…,"max":…,"mean":…,…},"tls":{…},
 "stages":null,
 "targets":[{"method":"GET","url":"http://…/users","requests":101,"errors":{"total":0,…},"latency":{…}},…],
 "origins":[{"origin":"http://api.example.com:80","targets":4,"connections":3},…],
 "thresholds":{"passed":true,"results":[{"expr":"p99<250ms","pass":true,"actual":6360.00,"limit":250000.00}]}}
```

`stopped_by` is `duration`, `requests`, `bailout`, `signal`, or `merged` for `wperfk merge`. `mode` is `closed` or `rate`. In `closed` mode, `latency` and `latency_uncorrected` are identical. `errors.status` counts responses ≥ 400; `errors.mismatch` counts `--expect-*` failures. `rate_achieved_pct`, `schedule_lag_max_us` and `rate_limited_by` (`none`, `connections` or `unknown`) are `null` in `closed` mode. `origins` is `null` without `--targets`, else one object per origin (in order of first appearance): `origin` (`scheme://host:port`), `targets` and `connections`. `targets` is `null` without `--targets`, else one object per target in file order: `method`, `url`, `requests`, `errors` (`total`, `read`, `write`, `timeout`, `status`, `mismatch`) and `latency` (as above, or `null` past the memory cap). `stages` is `null` without `--stages`, else one object per stage: `duration_s`, `from`, `to`, `unit` (`req/s` or `connections`), `requests`, `achieved_pct` (`null` for connection stages and 0 s steps) and `latency` (as above). `connect` is the TCP connect time and `tls` the TLS handshake after it, one value per connection opened; `reconnects` counts new connections that were not caused by an error: the server closed the connection (`Connection: close`, or its idle timeout while nothing was in flight), or `--no-keepalive`. The text report prints `Reconnects:` when there were any, and `Connect:` / `TLS:` lines with `--latency` or `--no-keepalive`. In `thresholds`, `actual` and `limit` are in µs for latency and lag, in % for `achieved` and `errors<N%`, and plain numbers otherwise; `actual` is `null` when there was no data.

## Release assets

Each `v*` tag publishes:

- `wperfk_<version>_<os>_<arch>.tar.gz`, or `.zip` for Windows. `os` is `linux`, `darwin` or `windows`; `arch` is `amd64` or `arm64`. The binary, LICENSE, NOTICE and README sit at the archive root.
- `wperfk_<version>_darwin_universal.tar.gz`: one macOS binary for both Intel and Apple Silicon.
- `wperfk_<version>_freebsd_amd64.tar.gz` (tier 2): published when the FreeBSD build passes; it never blocks a release.
- `wperfk_<version>_checksums.txt`, one `sha256  filename` line per archive (`sha256sum` format).
- GitHub build-provenance attestations for every archive.

| Platform | Linking | Runs on | HTTP/3 |
|---|---|---|---|
| Linux | fully static (musl; Alpine's OpenSSL 3.5) | any distro, glibc or musl | yes |
| macOS | OpenSSL 3.5 LTS built from source and linked statically | macOS 11 Big Sur and later | yes |
| Windows | fully static (MinGW, UCRT; MSYS2's OpenSSL, 4.1 at the time of writing) | Windows 10 / Server 2016 and later; system DLLs only | yes |
| FreeBSD | fully static (the `openssl` package, 3.5) | FreeBSD 14 and later | yes, if that package installs; not checked |

HTTP/3 is built in when the OpenSSL found at build time is 3.5 or later. The release workflow fails a Linux, macOS or Windows build that lacks it, and `tools/verify-release.sh` checks it again.

Every binary is stripped, and each is smoke-tested before it is packaged. The release stays a draft until every archive passes `tools/verify-release.sh` on a clean runner of its own platform (checksum, version, static/dylib/minimum-OS checks, and a real load run). To dry-run the whole pipeline without publishing, run the `release` workflow manually from the Actions tab.

## Building from source

```sh
git clone https://github.com/sumeetchhetri/wperfk
cd wperfk
git submodule update --init   # not --recursive: deps/*'s own submodules are not needed
make                      # Linux: needs libssl-dev
make                      # macOS: needs `brew install openssl@3` (auto-detected)
make WITH_LUAJIT=/prefix  # optional: use an installed LuaJIT 2.1
make WITH_OPENSSL=/prefix # optional: use a specific OpenSSL (>= 3.5 adds HTTP/3)
make HTTP3=0              # optional: without HTTP/3 even with OpenSSL >= 3.5 (HTTP3=1 forces it)
make STATIC=1 VERSION=x.y # release-style build (use Alpine/musl on Linux)
make check                # unit tests (parsers, thresholds, histogram files, targets/HAR, HTTP/2 requests)
tests/smoke.sh ./wperfk   # end to end: HTTP, HTTPS, every script in scripts/, the CO correction, HTTP/2 (needs `pip install h2`)
make fuzz && tests/fuzz.sh 60   # libFuzzer + ASan/UBSan on every input parser (needs clang)
bench/bench.py --tools wperfk=./wperfk,wrk=/path/wrk,oha=/path/oha   # comparison (needs Go for the server)
```

On Windows, build in an [MSYS2](https://www.msys2.org) UCRT64 shell (CLANGARM64 on ARM64):

```sh
pacman -S --needed make git zip mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-openssl
make STATIC=1                    # produces wperfk.exe; CLANGARM64: make STATIC=1 CC=clang
```

Cross-compiling for Windows from Linux (MinGW-w64) needs a host LuaJIT 2.1 for the embedded bytecode:

```sh
make STATIC=1 CC=x86_64-w64-mingw32-gcc-posix WITH_OPENSSL=/path/to/mingw/openssl \
     HOST_LUAJIT=/path/to/host/luajit \
     LUAJIT_MAKEFLAGS="CC=gcc HOST_CC=gcc CROSS=x86_64-w64-mingw32- TARGET_SYS=Windows"
```

## Roadmap

| Phase | Scope | Status |
|---|---|---|
| P0 | Bootstrap from wrk2; LuaJIT 2.1; Apple Silicon and OpenSSL 3 fixes; CI (Linux x64/arm64, macOS arm64) with smoke tests | ✅ done |
| P1a | Optional `-R` (closed loop without it), `-m`, `--body`, `--body-file`, `--json` with status-code breakdown, static-safe embedded Lua module, release workflow and asset naming | ✅ done |
| P1b | `delay()`, `stats(p)`, monotonic clock, `-p`, `-n`, `--warmup`, `--bailout`, rate units, 100 ms stop latency | ✅ done |
| P2 | Windows x64 and ARM64: wepoll backend, Winsock shims, Ctrl+C handling, CI and release | ✅ done |
| P3 | Release hardening: macOS 11+ builds (pinned OpenSSL from source), macOS universal binary, FreeBSD, stripped binaries, release dry run | ✅ done |
| P4 | Homebrew tap, Scoop bucket, winget | ✅ done |
| P5 | `--progress`, `--targets`, `--hist-out` + `merge`, `--expect-*`, `--status-codes`, mTLS/SNI/verify, `--resolve` | ✅ done |
| P6 | Unix sockets, HAR import, Prometheus exporter, llhttp in place of the archived `http_parser` | ✅ done |
| P7–P11 | CI and release fixes found by the first real runs; every release asset verified on its own platform | ✅ done |
| P12 | `--threshold` (exit 4, also on `merge`); target-rate achieved %, schedule lag and cause in `-R` mode | ✅ done |
| P13 | Tests: a stalling server that proves the CO correction, unit tests (`make check`), libFuzzer targets in CI; fixes for what fuzzing found | ✅ done |
| P14 | Connection lifecycle: idle closes reconnect instead of counting as errors, `--no-keepalive`, connect/TLS timing, `--source-ip`; fixes for silent refused connects, false timeouts and stale state after a reconnect | ✅ done |
| P15 | `bench/` harness and CI gate against wrk and wrk2 (`bench/bench.py`); closed-loop connections open directly, removing a server-idle gap from 1000 connections | ✅ done |
| P16 | Microsecond send scheduling in `-R` mode (`epoll_pwait2`, kqueue, a 1 ms fallback), and corrected latency that counts only server-caused delay. At 10k req/s, corrected p50 went from 1.03 ms (wrk2 too) to 58 µs | ✅ done |
| P17 | HTTP/1.1 pipelining for every request source: `-p` with Lua `request()` (it was dropped) and `--targets` (it worked, but warned that it didn't) | ✅ done |
| P18 | `--stages`: rate and connection ramps in one run, exact per-stage schedules and stats; every thread stops exactly at the end of the run (a slow `-R` could overrun `-d` by up to 2 s) | ✅ done |
| P19 | `--interval-out`: one JSON line per interval (counts, errors, status codes, stage, exact sparse histograms), aligned to the run origin; `merge --intervals` merges nodes by index | ✅ done |
| P20 | Per-target statistics: requests, errors and latency per `--targets` entry in `--json` and the `--latency` report; C serves the targets (no Lua call per request) | ✅ done |
| P21 | Targets on more than one origin: one origin per connection, connections split by targets per origin, http and https mixed, `--resolve` per host | ✅ done |
| P22 | HTTP/2 via nghttp2: `--http2` (TLS, ALPN) and `--h2c`, `-p` concurrent streams, per-stream latency and CO correction, GOAWAY reconnects, `errors.reset` | ✅ done |
| P23 | HTTP/3 via ngtcp2 + nghttp3 (`--http3`), built in with OpenSSL ≥ 3.5: every release binary except FreeBSD's is checked to have it | ✅ done |
| P24 | Performance pass: writes without `epoll_ctl` churn (4 calls per request in wrk and wrk2, now 2 per connection), a timer heap instead of wrk's list, `--busy-poll` for same-host benchmarks, and the bench gate's req/s tolerance split from CPU's | ✅ done |
| P25 | Website and documentation: a Docusaurus site built from `docs/` (guides, concepts, how-tos, full reference, downloads, benchmarks, release notes), the wperfk logo, and a Pages workflow | ✅ done |
| P26 | Plain `-R` uses the global schedule (evenly spaced from the first request, all connections open at once): no wrk2 5 ms connection stagger, no 10 s calibration; a `-c` that is not a multiple of `-t` opens every connection | ✅ done |
| P27 | FreeBSD CI green: the first `Req/Sec` sample after `--warmup` could divide by zero and abort clang builds; histograms refuse out-of-range values; FreeBSD loopback limits (accept queue, RST rate limit) raised in CI | ✅ done |
| P28 | 1.0 release: version 1.0, release notes, docs versioned as 1.0 | ✅ done |
| P29 | Release version `1.0` (tag `v1.0`), not `1.0.0` | ✅ done |
| P30 | Release CI green on every platform: HTTP/3 skips an address whose UDP port is closed (`localhost` as `::1`), Windows reports print real numbers and `--source-ip` works, vendored ngtcp2 headers win over installed ones, sturdier smoke tests, rate-mode CPU budget 2.0× wrk2 | ✅ done |
| P31 | Test servers start at once on Intel macOS (no reverse DNS lookup at bind); the smoke suite prints a server's errors if one fails to start | ✅ done |

wperfk is the load engine of [GATF](https://github.com/sumeetchhetri/gatf). Scenarios, reports, distributed workers, data feeders and non-HTTP protocols live in GATF; wperfk stays a fast, portable HTTP engine.

How wperfk compares with k6, Gatling, Locust, oha, vegeta and others, and why the phases are in this order: [docs/COMPARISON.md](docs/COMPARISON.md).

## Known limitations

- **Platform coverage follows LuaJIT:** x86/x64, arm64, ppc, mips. riscv64 is not supported upstream; a PUC Lua 5.1 fallback build is planned, but scripts using `ffi` won't run on it.
- **Windows throughput will be lower than Linux** on the same hardware. For high connection counts, widen the ephemeral port range: `netsh int ipv4 set dynamicport tcp start=10000 num=55535`. wepoll relies on the undocumented AFD interface, as libuv does.
- **On Windows, output uses CRLF line endings,** including `--json`. It is still valid JSON.
- **Windows named pipes are not supported.** `--unix-socket` uses AF_UNIX, which Windows supports from Windows 10 1803.

## Credits

wperfk exists because of **wrk** (Will Glozer), **wrk2** (Gil Tene, Mike Barker), **autocannon** (Matteo Collina and contributors) and **vegeta** (Tomás Senart and contributors). It also builds on:

- the redis `ae` event loop (Salvatore Sanfilippo)
- llhttp (Fedor Indutny and Node.js contributors)
- nghttp2 (Tatsuhiro Tsujikawa and contributors), MIT, pinned submodule `deps/nghttp2`; the Makefile builds its library sources directly (no cmake or autotools)
- ngtcp2 and nghttp3 (Tatsuhiro Tsujikawa and contributors), MIT, pinned submodules `deps/ngtcp2`, `deps/nghttp3`; built the same way, only with HTTP/3
- LuaJIT (Mike Pall)
- HdrHistogram C (Michael Barker)
- TinyMT (Saito & Matsumoto)
- wepoll (Bert Belder)

## License

[Apache License 2.0](LICENSE). Third-party notices are in [NOTICE](NOTICE).
