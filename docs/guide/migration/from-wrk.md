---
title: From wrk and wrk2
sidebar_position: 2
description: wrk and wrk2 command lines and Lua scripts run on wperfk unchanged; what is different and what is new.
---

# From wrk and wrk2

wperfk is based on wrk2, and both wrk's and wrk2's command lines and Lua scripts run on it unchanged. Replace the binary name and keep going:

```bash
wrk   -t4 -c100 -d30s --latency -s script.lua URL            # wrk
wrk2  -t4 -c100 -d30s -R 2000 --latency URL                   # wrk2 (its binary is also called wrk)
wperfk -t4 -c100 -d30s --latency -s script.lua URL            # same as wrk: closed loop
wperfk -t4 -c100 -d30s -R 2000 --latency URL                  # same as wrk2: constant rate
```

## What is the same

- `-t`, `-c`, `-d`, `-s`, `-H`, `-L/--latency`, `-U/--u_latency`, `-B/--batch_latency`, `--timeout`, `-R/--rate`, `-v`; units such as `10k`, `2m`.
- The text report's layout, so scripts that scrape it keep working.
- The Lua API: `setup`, `init`, `request`, `response`, `done`, the `wrk` table, `wrk.format`, `wrk.lookup`, `wrk.connect`, `thread:get/set/stop`, `thread.addr`, and the latency and request statistics objects in `done()`. wrk's later additions are there too: `delay()`, `wrk.time_us()`, and `latency(p)` as a percentile. See the [Lua API](../../reference/lua-api.md).
- Latency in rate mode is corrected for coordinated omission, as in wrk2.

## What is different

| | wrk | wrk2 | wperfk |
|---|---|---|---|
| Without `-R` | Closed loop | Error: `-R` is required | Closed loop |
| With `-R` | Not available | Open loop | Open loop |
| Send timer precision | n/a | 1 ms, +0.5 ms | ~0.1 ms |
| Client lateness in latency | n/a | Counted as latency (~1 ms floor) | Reported separately as schedule lag |
| Rate-mode schedule | n/a | One per connection; connections open 5 ms apart | One for the run, evenly spaced; connections open at once |
| First 10 s of a rate run | n/a | Dropped from latency ("calibration") | Kept; use `--warmup` to exclude a start-up |
| `-c` not a multiple of `-t` | Remainder not opened | Remainder not opened | Spread over the threads; all open |
| Header line | | | `Mode:` names the model, and says if latency is corrected |
| Rate not reached | n/a | Silent | `Rate:` line with achieved %, lag and cause |
| Idle close by server | Read error | Read error | Reconnect, not an error |
| Timeouts | Every connection | Every connection | Only requests in flight |
| HTTP parser | http_parser | http_parser | llhttp |
| LuaJIT | 2.1 beta3 | 2.0.3 | 2.1 (pinned submodule) |
| Platforms | POSIX, built from source | POSIX, built from source; no Apple Silicon | Linux, macOS (incl. Apple Silicon), Windows, FreeBSD; static binaries |

Numbers from wrk2 and wperfk at the same rate are not directly comparable below about a millisecond: wrk2's timer rounding adds up to a millisecond to every request, and wperfk's does not. Expect wperfk's corrected percentiles to be lower on fast servers.

## What is new

Everything in the [reference](../../reference/cli.md); the most useful on day one:

- `-p N` pipelining with any request source, and HTTP/2 (`--http2`, `--h2c`) and HTTP/3 (`--http3`) streams.
- `--stages` for ramps and steps in one run.
- `--json` for scripts and CI, and `--threshold 'p99<250ms'` for a pass/fail exit code.
- `-m`, `--body`, `--body-file`: methods and bodies without a script.
- `--targets` (vegeta format or HAR): many requests without a script, with statistics per target.
- `-n` (stop after N requests), `--warmup`, `--bailout`, `--expect-status`, `--expect-body`.
- `--hist-out` and `wperfk merge` for exact distributed results.
- `--verify`, `--cacert`, `--cert`/`--key`, `--sni`, `--resolve`, `--unix-socket`, `--source-ip`.

## Scripts that need attention

Almost none. Two cases:

- A script that defines `request()` cannot be combined with `--targets`: wperfk serves targets itself.
- A `request()` that returns several requests in one string (wrk's pipelining trick, as in `scripts/pipeline.lua`) keeps working; `-p` is then ignored with a warning, because the script already decides the batch.
