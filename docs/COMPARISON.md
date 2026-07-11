# wperfk compared with other load-testing tools

Status as of November 2026. This compares wperfk `0.1.0-dev` (written after P11, updated as each phase lands) with the tools people actually pick between. Facts about other tools come from their current docs and releases; "?" means not verified.

## 1. Two classes of tool

Load-testing tools fall into two classes. They should not be compared on the same axis.

| Class | What it is | Tools |
|---|---|---|
| **A. Load generators** | Hit one or a few endpoints as hard or as precisely as possible, then report latency. One binary, flags, an optional small script. | wrk, wrk2, **wperfk**, oha, vegeta, bombardier, autocannon, hey, h2load |
| **B. Scenario frameworks** | Model user journeys (login, browse, checkout), think time, many protocols, checks, CI thresholds, reports, cloud/distributed runners. | k6, Gatling, Locust, JMeter, Artillery |

wperfk is a class A tool. Its job is to be the best one, and to borrow from class B only the features that CI pipelines need (thresholds, time series, reports). It should not try to become k6.

## 2. Feature matrix

✓ = built in, ◐ = partial / plugin / extension, ✗ = no

| | **wperfk** | wrk | wrk2 | oha | vegeta | bombardier | h2load | k6 | Gatling | Locust | JMeter |
|---|---|---|---|---|---|---|---|---|---|---|---|
| Engine | C, event loop | C | C | Rust, tokio | Go | Go, fasthttp | C, nghttp2 | Go + JS VM | JVM | Python, gevent | JVM threads |
| Scripting | Lua (wrk-compatible) | Lua | Lua | ✗ | ✗ (target files) | ✗ | ✗ | JS / TS | Java, Kotlin, Scala, JS | Python | GUI / XML, Groovy |
| Closed loop (max throughput) | ✓ | ✓ | ✗ | ✓ | ✗ | ✓ | ✓ | ✓ (VU executors) | ✓ | ✓ | ✓ |
| Open loop (constant rate) | ✓ `-R` | ✗ | ✓ | ✓ `-q` | ✓ | ✓ `-r` | ✓ | ✓ (arrival-rate) | ✓ | ◐ (per-user pacing) | ◐ (plugin / 5.5+) |
| CO-corrected latency | ✓ | ✗ | ✓ | ◐ `--latency-correction` | ◐ open model only | ✗ | ✗ | ◐ open model + `dropped_iterations` | ◐ open model | ✗ | ✗ |
| Ramps / stages | **✗** | ✗ | ✗ | ✗ | ◐ (linear, sine pacers) | ✗ | ✗ | ✓ | ✓ | ✓ | ✓ |
| HTTP/1.1 pipelining | ✓ `-p` | via Lua | via Lua | ✗ | ✗ | ✗ | ✗ | ✗ | ✗ | ✗ | ✗ |
| HTTP/2 | **✗** | ✗ | ✗ | ✓ | ✓ | ◐ | ✓ | ✓ | ✓ | ◐ | ◐ |
| HTTP/3 | ✗ | ✗ | ✗ | ◐ experimental | ✗ | ✗ | ✓ | ◐ extension? | ✗ | ✗ | ◐ plugin |
| WebSocket / gRPC | ✗ | ✗ | ✗ | ✗ | ✗ | ✗ | ✗ | ✓ / ✓ | ✓ / ◐ | ◐ | ◐ |
| Response checks | ✓ `--expect-*`, Lua | Lua | Lua | ✗ | ✗ | ✗ | ✗ | ✓ checks | ✓ | ✓ | ✓ |
| **SLO thresholds → exit code** | ✓ `--threshold` (P12) | ✗ | ✗ | ✗ | ✗ | ✗ | ✗ | ✓ | ✓ assertions | ◐ | ◐ |
| Per-endpoint stats | **✗** (aggregate only) | ✗ | ✗ | ✗ | ✗ | ✗ | ✗ | ✓ tags | ✓ | ✓ | ✓ |
| Data feeders (CSV, shared) | ◐ Lua per thread | ◐ | ◐ | ✗ | ✗ | ✗ | ✗ | ✓ SharedArray | ✓ feeders | ✓ | ✓ |
| Live metrics | ✓ Prometheus pull, `--progress` | ✗ | ✗ | ✓ TUI | ✗ | ✓ bar | ✗ | ✓ many outputs | ✓ | ✓ web UI | ✓ |
| Time-series output | **✗** | ✗ | ✗ | ◐ | ✓ per-request log | ✗ | ✗ | ✓ JSON, CSV, Prometheus RW, OTel, Influx | ✓ | ✓ CSV | ✓ JTL |
| HTML report | **✗** | ✗ | ✗ | ✗ | ✓ plot | ✗ | ✗ | ✓ web dashboard | ✓ (its main selling point) | ✓ | ✓ |
| Distributed | ◐ exact offline `merge` | ✗ | ✗ | ✗ | ◐ merge result files | ✗ | ✗ | ◐ k6-operator / cloud | ◐ Enterprise only | ✓ master/worker | ✓ (painful) |
| Static prebuilt binaries | ✓ Linux, macOS, Windows x64+ARM64, FreeBSD | ✗ | ✗ | ✓ | ✓ | ✓ | distro pkgs | ✓ | ✗ (JVM) | ✗ (pip) | ✗ (JVM) |
| Licence | Apache 2.0 | Modified Apache 2.0 | Apache 2.0 | MIT | MIT | MIT | MIT | **AGPL 3.0** | Apache 2.0 | MIT | Apache 2.0 |
| **Feature coverage** | **56%** | **17%** | **22%** | **36%** | **36%** | **25%** | **25%** | **86%** | **78%** | **67%** | **69%** |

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
| G1 | **No HTTP/2 (or h2c)** | oha, vegeta, h2load, k6, Gatling | Most production APIs behind ALBs, CDNs and Envoy speak h2. gRPC needs it. This is the most common reason to pick oha over wrk today. | Use nghttp2 (MIT) in non-blocking callback mode, driven by `ae`. One h2 session per connection. `-p N` becomes max concurrent streams. Decide by ALPN, or `--h2c` for prior knowledge. Don't write our own framer. |
| G2 | **No load shapes (only constant `-R`)** | k6, Gatling, Locust, vegeta (pacers) | Step and ramp tests find the knee of the latency curve. That is the most common question a load test answers. | `--stages 30s:100,2m:5000,30s:0` (rate) and the same for `-c` in closed mode. wrk2 schedules per connection (`R/c` per connection), so make the per-connection schedule a function of elapsed time. Phase markers go in `--json` and the time series. |
| G3 ✅ P12 | **No SLO thresholds** | k6 thresholds, Gatling assertions | `--expect-*` checks correctness, not performance. CI pipelines need "fail if p99 > 250 ms". This is k6's main CI feature. | `--threshold 'p99<250ms' --threshold 'errors<0.1%' --threshold 'rps>900'`. Evaluate against the existing HdrHistograms. Exit code 4. Optional `abort` to stop early, like k6's `abortOnFail`. Little code. |
| G4 ✅ P12 | **No warning when the target rate is not reached** | k6 (`dropped_iterations`) | With `-R 50000 -c 10`, the schedule falls behind. The latency is correctly inflated, but nothing tells the user why. People blame the server. | Track scheduled vs sent per connection. Report `rate_achieved` and `schedule_lag_max` in text and JSON. Warn when achieved < 95% of target or lag > 1 s, and suggest raising `-c`. |
| G5 | **No time-series output** | k6, Gatling, vegeta, Locust, JMeter | An end-of-run summary hides the moment latency spiked, a GC pause, or autoscaling. Prometheus pull is approximate and misses short runs. | `--interval-log FILE` in the standard **HdrHistogram interval log** format (one histogram per second). Existing tools such as HistogramLogAnalyzer read it, and it stays exactly mergeable across nodes, which none of the competitors can say. Add OTLP / Prometheus remote-write push later. |

### Tier 2: these make it a good tool

| # | Gap | Approach |
|---|---|---|
| G6 | **Aggregate-only stats for `--targets`/HAR.** The user can't see which endpoint is slow. | One histogram per target (they're fixed-size). Add `--group-by target` in text and JSON. A Lua `wrk.tag(name)` call in `request()` gives the same for scripts. |
| G7 | **All targets must share one origin.** A real HAR session spans API, auth and CDN, and those requests are skipped. | One connection pool per origin per thread. Even simple version: allow N origins, round-robin as now. |
| G8 | **No shared data across threads.** Lua environments are per thread, so `users.csv` has to be split by hand. Gatling feeders and k6 `SharedArray` handle this. | `--data users.csv`, loaded once, read-only and shared, plus an atomic cursor: `wrk.data.next()`. No general shared mutable state; that keeps it lock-free. |
| G9 | **No published, reproducible benchmark.** The README says "best engineered" but shows no evidence. Also no proof that the llhttp swap, Windows shim and new counters didn't make it slower than wrk. | Add a `bench/` harness with a fixed server (nginx or a Go hello-world, pinned with `taskset`). Compare wrk, wrk2, wperfk, oha, vegeta, bombardier and k6 on: max req/s per client core, client CPU at a fixed 10k req/s, RSS at 10k connections, and the latency floor added by the tool. Run it in CI as a regression gate against wrk. |
| G10 ✅ P13 | **No test that proves the CO correction.** smoke.sh only checks that runs complete. | Test server with `--stall 1s every 10s`. At `-R 1000`, assert that corrected p99 ≥ ~1 s and uncorrected p99 is much lower. This is wrk2's famous demo, turned into a test. Also add unit tests for the rate parser, the targets and HAR parsers, and histogram merge. Fuzz the targets and HAR parsers. |
| G11 | **Connection lifecycle.** A server closing an idle keep-alive connection counts as a read error. There's no connect or TLS handshake timing, and no new-connection-per-request mode. | Reconnect transparently and count it as `errors.reconnect`, not `read`. Add `--no-keepalive`. Add connect and TLS histograms (oha shows DNS and dial time). Add `--source-ip` (a list) to get past ~64k ephemeral ports per box. |
| G12 | **No HTML report.** Gatling wins evaluations on this alone. | `wperfk report run.json [interval.hlog] > report.html`: one self-contained file, latency-over-time chart and percentile spectrum. Runs offline, no server. |

### Tier 3: worth doing, but not urgent

| # | Gap | Note |
|---|---|---|
| G13 | Distributed runs need manual start alignment | `wperfk agent` and `wperfk run --agents a,b,c`: synchronised start time, rate split across nodes, histograms pulled back automatically. Locust has this; k6 OSS needs Kubernetes. With static binaries this could be a real differentiator. |
| G14 | gRPC (unary) | Comes almost free after G1: protobuf bytes from a file or Lua, `content-type: application/grpc`, trailers. |
| G15 | WebSocket | Upgrade, then send and receive frames from Lua. Medium effort. Only worth it if users ask. |
| G16 | Config file | `--config run.toml` for reproducible runs; also echo the effective config in `--json`. |
| G17 | riscv64 | Already planned (PUC Lua 5.1 fallback). |
| G18 | HTTP proxy, redirects, compression | Low value for benchmarking. oha has them. Add only if asked. |

### Deliberately out of scope (say so in the README)

Browser and real-user testing, GUIs, JMS/MQTT/JDBC, full virtual-user journeys with think time and correlation. **Use k6 or Gatling for these.** A short "When to use something else" section in the README builds more trust than pretending to cover everything.

## 5. Roadmap

One gap per phase where possible; each phase is one patch and one commit.

| Phase | Scope | Gaps | Status |
|---|---|---|---|
| P12 | `--threshold` (exit 4, also on `merge`); achieved %, schedule lag and cause in `-R` mode | G3, G4 | ✅ |
| P13 | Tests: stalling server proving the CO correction; unit tests (rate parser, targets, HAR, merge); parser fuzzing | G10 | ✅ |
| P14 | Connection lifecycle: transparent reconnect, `--no-keepalive`, connect/TLS histograms, `--source-ip` | G11 | |
| P15 | `bench/` harness, published results, CI regression gate against wrk | G9 | |
| P16 | `--stages` for rate and connections | G2 | |
| P17 | Per-second HdrHistogram interval log | G5 | |
| P18 | Per-target stats, `wrk.tag()` | G6 | |
| P19 | Targets on several origins | G7 | |
| P20 | HTTP/2 (h2, h2c) via nghttp2 | G1 | |
| P21 | Unary gRPC | G14 | |
| P22 | `wperfk report` HTML | G12 | |
| P23 | Shared read-only data feeder | G8 | |
| P24 | Agent mode for coordinated distributed runs | G13 | |
| later | WebSocket, config file, riscv64, proxy/redirects/compression | G15–G18 | |

Tests (P13) and the benchmark gate (P15) come before the large engine changes. That way any regression from stages, per-target stats or HTTP/2 is caught. HTTP/2 is the largest adoption gap, but it is also the deepest change to the engine, so it comes after the gate.

## 6. Positioning in one line

> **wperfk: wrk and wrk2 in one static binary for every OS, with CO-correct latency, exactly mergeable results and CI thresholds. Use k6 or Gatling when you need user journeys; use wperfk when you need the truth about one endpoint.**
