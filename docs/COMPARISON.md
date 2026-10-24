# wperfk compared with other load-testing tools

Status as of November 2026. This compares wperfk `0.1.0-dev` (written after P11, updated as each phase lands) with the tools people actually pick between. Facts about other tools come from their current docs and releases; "?" means not verified.

## 1. Two classes of tool

Load-testing tools fall into two classes. They should not be compared on the same axis.

| Class | What it is | Tools |
|---|---|---|
| **A. Load generators** | Hit one or a few endpoints as hard or as precisely as possible, then report latency. One binary, flags, an optional small script. | wrk, wrk2, **wperfk**, oha, vegeta, bombardier, autocannon, hey, h2load |
| **B. Scenario frameworks** | Model user journeys (login, browse, checkout), think time, many protocols, checks, CI thresholds, reports, cloud/distributed runners. | k6, Gatling, Locust, JMeter, Artillery |

wperfk is a class A tool and the load engine of [GATF](https://github.com/sumeetchhetri/gatf), which is the class B platform: scenarios, open-model stages across engines, thresholds, live metrics export, reports, elastic workers, gRPC/GraphQL/WebSocket steps, data matrices. wperfk's job is to be the best class A engine: fast, the same on every OS, and deep on HTTP (pipelining, HTTP/2, HTTP/3). It adds only the primitives GATF drives (exit-code thresholds, stages, interval output, per-target stats) and leaves everything else to GATF. Gaps marked **→ GATF** below are closed there, not here.

## 2. Feature matrix

✓ = built in, ◐ = partial / plugin / extension, ✗ = no

| | **wperfk** | wrk | wrk2 | oha | vegeta | bombardier | h2load | k6 | Gatling | Locust | JMeter |
|---|---|---|---|---|---|---|---|---|---|---|---|
| Engine | C, event loop | C | C | Rust, tokio | Go | Go, fasthttp | C, nghttp2 | Go + JS VM | JVM | Python, gevent | JVM threads |
| Scripting | Lua (wrk-compatible) | Lua | Lua | ✗ | ✗ (target files) | ✗ | ✗ | JS / TS | Java, Kotlin, Scala, JS | Python | GUI / XML, Groovy |
| Closed loop (max throughput) | ✓ | ✓ | ✗ | ✓ | ✗ | ✓ | ✓ | ✓ (VU executors) | ✓ | ✓ | ✓ |
| Open loop (constant rate) | ✓ `-R` | ✗ | ✓ | ✓ `-q` | ✓ | ✓ `-r` | ✓ | ✓ (arrival-rate) | ✓ | ◐ (per-user pacing) | ◐ (plugin / 5.5+) |
| CO-corrected latency | ✓ | ✗ | ✓ | ◐ `--latency-correction` | ◐ open model only | ✗ | ✗ | ◐ open model + `dropped_iterations` | ◐ open model | ✗ | ✗ |
| Ramps / stages | ✓ `--stages` (P18) | ✗ | ✗ | ✗ | ◐ (linear, sine pacers) | ✗ | ✗ | ✓ | ✓ | ✓ | ✓ |
| HTTP/1.1 pipelining | ✓ `-p` (any request source) | via Lua | via Lua | ✗ | ✗ | ✗ | ✗ | ✗ | ✗ | ✗ | ✗ |
| HTTP/2 | ✓ `--http2`, `--h2c` (P22) | ✗ | ✗ | ✓ | ✓ | ◐ | ✓ | ✓ | ✓ | ◐ | ◐ |
| HTTP/3 | ✓ `--http3` (P23; builds with OpenSSL ≥ 3.5) | ✗ | ✗ | ◐ experimental | ✗ | ✗ | ✓ | ◐ extension? | ✗ | ✗ | ◐ plugin |
| WebSocket / gRPC | ✗ | ✗ | ✗ | ✗ | ✗ | ✗ | ✗ | ✓ / ✓ | ✓ / ◐ | ◐ | ◐ |
| Response checks | ✓ `--expect-*`, Lua | Lua | Lua | ✗ | ✗ | ✗ | ✗ | ✓ checks | ✓ | ✓ | ✓ |
| **SLO thresholds → exit code** | ✓ `--threshold` (P12) | ✗ | ✗ | ✗ | ✗ | ✗ | ✗ | ✓ | ✓ assertions | ◐ | ◐ |
| Per-endpoint stats | ◐ per `--targets` entry (P20), not for Lua scripts | ✗ | ✗ | ✗ | ✗ | ✗ | ✗ | ✓ tags | ✓ | ✓ | ✓ |
| Data feeders (CSV, shared) | ◐ Lua per thread | ◐ | ◐ | ✗ | ✗ | ✗ | ✗ | ✓ SharedArray | ✓ feeders | ✓ | ✓ |
| Live metrics | ✓ Prometheus pull, `--progress` | ✗ | ✗ | ✓ TUI | ✗ | ✓ bar | ✗ | ✓ many outputs | ✓ | ✓ web UI | ✓ |
| Time-series output | ✓ `--interval-out` JSON lines, mergeable (P19) | ✗ | ✗ | ◐ | ✓ per-request log | ✗ | ✗ | ✓ JSON, CSV, Prometheus RW, OTel, Influx | ✓ | ✓ CSV | ✓ JTL |
| HTML report | **✗** | ✗ | ✗ | ✗ | ✓ plot | ✗ | ✗ | ✓ web dashboard | ✓ (its main selling point) | ✓ | ✓ |
| Distributed | ◐ exact offline `merge` | ✗ | ✗ | ✗ | ◐ merge result files | ✗ | ✗ | ◐ k6-operator / cloud | ◐ Enterprise only | ✓ master/worker | ✓ (painful) |
| Static prebuilt binaries | ✓ Linux, macOS, Windows x64+ARM64, FreeBSD | ✗ | ✗ | ✓ | ✓ | ✓ | distro pkgs | ✓ | ✗ (JVM) | ✗ (pip) | ✗ (JVM) |
| Licence | Apache 2.0 | Modified Apache 2.0 | Apache 2.0 | MIT | MIT | MIT | MIT | **AGPL 3.0** | Apache 2.0 | MIT | Apache 2.0 |
| **Feature coverage** | **81%** | **17%** | **22%** | **36%** | **36%** | **25%** | **25%** | **86%** | **78%** | **67%** | **69%** |

**Feature coverage** scores the 18 feature rows above: ✓ = 1, ◐ = ½, ✗ = 0, every row weighted equally. Engine and Licence are not scored. Any scripting language counts as ✓; "via Lua", "Lua" (a check you write yourself) and "distro pkgs" count as ½. The score measures breadth only, not speed, accuracy or quality. Class B frameworks score higher by design, because most of these rows are their territory. Within class A, compare wperfk with wrk, wrk2, oha and vegeta. The row is recomputed as each phase lands.

## 3. Where wperfk already wins

1. **One binary for both load models.** wrk users and wrk2 users no longer need two tools. Every other class A tool is either closed loop with an optional rate cap (oha, bombardier) or open loop only (vegeta).
2. **CO-corrected latency is the default in `-R` mode.** In class B, only k6's arrival-rate executors and Gatling's open injection come close, and they report latency from when the request was actually sent, not when it was scheduled.
3. **Exact distributed percentiles.** `--hist-out` plus `merge` combines HdrHistogram buckets. vegeta merges per-request logs (large files). k6 OSS has no multi-node merge without the operator or cloud.
4. **Portability and supply chain.** Static binaries for 4 OSes including Windows ARM64, checksums, build-provenance attestations, and every asset verified on its own platform. No other class A tool does all of these.
5. **The wrk Lua ecosystem runs unchanged.** Ten years of wrk scripts work as they are.
6. **Licence.** Apache 2.0 can be embedded in commercial pipelines and products. k6 is AGPL 3.0.
7. **Per-core efficiency (expected).** A C event loop with no GC should beat Go, Rust/tokio and JS VMs on requests per client core. **This is not yet proven**; see gap G9.

## 4. Gap analysis: what we can do better

Ranked by how often the gap makes someone choose another tool.

### Tier 1: these decide adoption

| # | Gap | Who has it | Why it matters | Suggested approach |
|---|---|---|---|---|
| G1 ✅ P22, P23 | **No HTTP/2 (or h2c), no HTTP/3** | oha, vegeta, h2load, k6, Gatling; HTTP/3: h2load, oha (experimental) | Most production APIs behind ALBs, CDNs and Envoy speak h2, and CDNs increasingly offer h3. This is the most common reason to pick oha over wrk today. | HTTP/2: nghttp2 (MIT) in non-blocking callback mode, driven by `ae`; one session per connection; `-p N` becomes max concurrent streams; ALPN, or `--h2c` for prior knowledge. HTTP/3: ngtcp2 + nghttp3 (MIT) on OpenSSL 3.5's QUIC API, UDP sockets in the same event loop (wepoll on Windows). No framers of our own. |
| G20 ✅ P16 | **Millisecond send timers in `-R` mode** (found by P15) | oha schedules in µs | At 1000 req/s, wperfk's corrected p50 is 994 µs against 183 µs uncorrected, and oha reports ~150 µs on the same server: about 0.8 ms of "latency" is the tool's own timer rounding. wrk2 has the same flaw. For a tool whose point is correct latency, this is the most important gap left. | µs deadlines in `ae`: `epoll_pwait2` (Linux ≥ 5.11, ns timeout), kqueue's `timespec`, and on wepoll/older kernels sleep to the last ms then finish with a short spin. Measure the slop itself in a test. |
| G19 ✅ P17 | **Pipelining only for static requests** | none in class A (wrk needs a script) | `-p` was dropped with any Lua `request()` (warning: "-p ignored"); with `--targets` it did work, but printed the same warning. Pipelined scripted traffic was impossible. | Ask `request()` N times per batch and write the batch at once; keep the batch latency rules wrk2 already has. |
| G2 ✅ P18 | **No load shapes (only constant `-R`)** | k6, Gatling, Locust, vegeta (pacers) | Step and ramp tests find the knee of the latency curve. That is the most common question a load test answers. | `--stages 30s:100,2m:5000,30s:0` (rate) and the same for `-c` in closed mode. wrk2 schedules per connection (`R/c` per connection), so make the per-connection schedule a function of elapsed time. Phase markers go in `--json` and the time series. |
| G3 ✅ P12 | **No SLO thresholds** | k6 thresholds, Gatling assertions | `--expect-*` checks correctness, not performance. CI pipelines need "fail if p99 > 250 ms". This is k6's main CI feature. | `--threshold 'p99<250ms' --threshold 'errors<0.1%' --threshold 'rps>900'`. Evaluate against the existing HdrHistograms. Exit code 4. Optional `abort` to stop early, like k6's `abortOnFail`. Little code. |
| G4 ✅ P12 | **No warning when the target rate is not reached** | k6 (`dropped_iterations`) | With `-R 50000 -c 10`, the schedule falls behind. The latency is correctly inflated, but nothing tells the user why. People blame the server. | Track scheduled vs sent per connection. Report `rate_achieved` and `schedule_lag_max` in text and JSON. Warn when achieved < 95% of target or lag > 1 s, and suggest raising `-c`. |
| G5 ✅ P19 | **No time-series output** | k6, Gatling, vegeta, Locust, JMeter | An end-of-run summary hides the moment latency spiked, a GC pause, or autoscaling. Prometheus pull is approximate and misses short runs. | Done as `--interval-out FILE`: one JSON line per interval (default 1 s), aligned to the run origin, with counts, errors, status codes, stage and the exact HdrHistogram buckets as sparse pairs; `wperfk merge --intervals` merges nodes by index, which none of the competitors can do exactly. Not the HdrHistogram interval log format: its V2 encoding needs zlib, and GATF reads JSON. Push (OTLP, remote-write) stays in GATF. |

### Tier 2: these make it a good tool

| # | Gap | Approach |
|---|---|---|
| G6 ✅ P20 | **Aggregate-only stats for `--targets`/HAR.** The user can't see which endpoint is slow. | One histogram per target (they're fixed-size). Add `--group-by target` in text and JSON. A Lua `wrk.tag(name)` call in `request()` gives the same for scripts. |
| G7 ✅ P21 | **All targets must share one origin.** A real HAR session spans API, auth and CDN, and those requests are skipped. | One connection pool per origin per thread. Even simple version: allow N origins, round-robin as now. |
| G8 → GATF | **No shared data across threads.** Lua environments are per thread, so `users.csv` has to be split by hand. Gatling feeders and k6 `SharedArray` handle this. | `--data users.csv`, loaded once, read-only and shared, plus an atomic cursor: `wrk.data.next()`. No general shared mutable state; that keeps it lock-free. |
| G9 ✅ P15 | **No published, reproducible benchmark.** The README says "best engineered" but shows no evidence. Also no proof that the llhttp swap, Windows shim and new counters didn't make it slower than wrk. | Add a `bench/` harness with a fixed server (nginx or a Go hello-world, pinned with `taskset`). Compare wrk, wrk2, wperfk, oha, vegeta, bombardier and k6 on: max req/s per client core, client CPU at a fixed 10k req/s, RSS at 10k connections, and the latency floor added by the tool. Run it in CI as a regression gate against wrk. |
| G10 ✅ P13 | **No test that proves the CO correction.** smoke.sh only checks that runs complete. | Test server with `--stall 1s every 10s`. At `-R 1000`, assert that corrected p99 ≥ ~1 s and uncorrected p99 is much lower. This is wrk2's famous demo, turned into a test. Also add unit tests for the rate parser, the targets and HAR parsers, and histogram merge. Fuzz the targets and HAR parsers. |
| G11 ✅ P14 | **Connection lifecycle.** A server closing an idle keep-alive connection counts as a read error. There's no connect or TLS handshake timing, and no new-connection-per-request mode. | Reconnect transparently and count it as `errors.reconnect`, not `read`. Add `--no-keepalive`. Add connect and TLS histograms (oha shows DNS and dial time). Add `--source-ip` (a list) to get past ~64k ephemeral ports per box. |
| G12 → GATF | **No HTML report.** Gatling wins evaluations on this alone. | `wperfk report run.json [interval.hlog] > report.html`: one self-contained file, latency-over-time chart and percentile spectrum. Runs offline, no server. |

### Tier 3: worth doing, but not urgent

| # | Gap | Note |
|---|---|---|
| G13 → GATF | Distributed runs need manual start alignment | `wperfk agent` and `wperfk run --agents a,b,c`: synchronised start time, rate split across nodes, histograms pulled back automatically. Locust has this; k6 OSS needs Kubernetes. With static binaries this could be a real differentiator. |
| G14 → GATF | gRPC (unary) | Possible since P22: GATF frames the protobuf message (5-byte gRPC prefix) as the body of an `--http2` request with `content-type: application/grpc` and `te: trailers`; Lua `response()` sees the `grpc-status` trailer. |
| G15 → GATF | WebSocket | Upgrade, then send and receive frames from Lua. Medium effort. Only worth it if users ask. |
| G16 → GATF | Config file | `--config run.toml` for reproducible runs; also echo the effective config in `--json`. |
| G17 | riscv64 | Already planned (PUC Lua 5.1 fallback). |
| G18 → GATF | HTTP proxy, redirects, compression | Low value for benchmarking. oha has them. Add only if asked. |

### Deliberately out of scope (say so in the README)

Browser and real-user testing, GUIs, JMS/MQTT/JDBC, full virtual-user journeys with think time and correlation. **These are GATF's (or k6's, Gatling's).** A short "When to use something else" section in the README builds more trust than pretending to cover everything.

## 5. Roadmap

One gap per phase where possible; each phase is one patch and one commit. Revised after P13 to keep wperfk to the engine and leave the platform to GATF, and after P15 to put the scheduler-precision finding first.

| Phase | Scope | Gaps | Status |
|---|---|---|---|
| P12 | `--threshold` (exit 4, also on `merge`); achieved %, schedule lag and cause in `-R` mode | G3, G4 | ✅ |
| P13 | Tests: stalling server proving the CO correction; unit tests (rate parser, targets, HAR, merge); parser fuzzing | G10 | ✅ |
| P14 | Connection lifecycle: idle-close reconnects, `--no-keepalive`, connect/TLS histograms, `--source-ip`; refused-connect, timeout and reconnect-state fixes | G11 | ✅ |
| P15 | `bench/` harness, CI gate against wrk and wrk2; fix for the closed-loop server-idle gap at ≥ 1000 connections | G9 | ✅ |
| P16 | Microsecond send scheduling; corrected latency counts only server-caused delay | G20 | ✅ |
| P17 | Pipelining for every request source | G19 | ✅ |
| P18 | `--stages` for rate and connections (what GATF's open-model stages drive) | G2 | ✅ |
| P19 | Per-interval JSON lines with mergeable histograms (what GATF's live view reads) | G5 | ✅ |
| P20 | Per-target stats in `--json` | G6 | ✅ |
| P21 | Targets on several origins | G7 | ✅ |
| P22 | HTTP/2 (h2, h2c) via nghttp2 | G1 | ✅ |
| P23 | HTTP/3 via ngtcp2 + nghttp3 | G1 | ✅ |
| P24 | Performance pass from the P15 profiles (oha's higher req/s per server core first) | G9 | |
| later | riscv64 | G17 | |
| GATF | Shared data, HTML reports, distributed workers, gRPC, WebSocket, config, proxy (see [GATF.md](GATF.md)) | G8, G12–G16, G18 | → GATF |

The benchmark gate (P15) now runs on every push, so any regression from the changes below is caught. HTTP/2 and HTTP/3 change the engine the most, so they come last among the features; HTTP/3 gets its own phase because UDP on Windows is the riskiest part of the plan.

### Measurements (`bench/bench.py`, updated with P16)

A 2-vCPU VM: server (Go, 1 core) on CPU 0, client on CPU 1, 5 s runs, median of 3. Latency in the rate scenarios is CO-corrected for all three tools (oha with `--latency-correction`, which is off by default). Indicative only: a small, shared machine.

| Scenario | Tool | Req/s | Client CPU µs/req | Peak RSS | p50 | p99 |
|---|---|---|---|---|---|---|
| closed, 64 conns | wperfk | 52,699 | 8.66 | 18 MB | 1.15 ms | 3.31 ms |
| | wrk | 53,024 | 9.07 | 18 MB | 1.21 ms | 3.68 ms |
| | oha | 66,493 | 12.22 | 113 MB | 888 µs | 3.39 ms |
| closed, 2000 conns | wperfk | 38,451 | 10.89 | 18 MB | 47.0 ms | 79.9 ms |
| | wrk | 38,712 | 11.36 | 18 MB | 48.8 ms | 79.9 ms |
| | oha | 45,556 | 16.99 | 163 MB | 41.7 ms | 78.9 ms |
| 10k req/s, 64 conns | wperfk | 9,688 | 31.41 | 18 MB | **58 µs** | **426 µs** |
| | wrk2 | 9,686 | 23.25 | 18 MB | 1.03 ms | 2.48 ms |
| | oha | 9,994 | 27.10 | 23 MB | 245 µs | 2.03 ms |
| 1k req/s, 10 conns | wperfk | 996 | 24.92 | 18 MB | 195 µs | 615 µs |
| | wrk2 | 996 | 33.63 | 18 MB | 960 µs | 2.43 ms |
| | oha | 1,000 | 91.40 | 18 MB | 154 µs | 412 µs |

What they show:
- **Closed loop:** wperfk matches wrk on cost and memory (the CI gate holds it there). P15 fixed a gap from 1000 connections, where wperfk had left the server ~25% idle.
- **Rate mode:** since P16, wperfk's corrected latency is the lowest of the three at 10k req/s and close to oha at 1k. wrk2's ~1 ms floor is its own timer rounding. The price is CPU: 1.35× wrk2 at 10k (more wakeups, by design), and the gate allows up to 1.35× at 20k. At 1k req/s wperfk uses less CPU than wrk2 and a quarter of oha's.
- **oha** gets 18–26% more req/s from the same one-core server in closed loop, with 40–56% more CPU per request and 6–9× the memory. Its request timing apparently lets the server work more efficiently. Worth understanding in P24.
- vegeta, bombardier and k6 could not be built in this VM. The `bench` workflow (manual) runs all seven on a GitHub runner.

## 6. Positioning in one line

> **wperfk: wrk and wrk2 in one static binary for every OS, with CO-correct latency, exactly mergeable results and CI thresholds, and the load engine of GATF. Use GATF (or k6, Gatling) for user journeys; use wperfk when you need the truth about an HTTP endpoint.**
