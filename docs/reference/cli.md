---
title: Command line
sidebar_position: 2
description: Every wperfk option and the merge command, with defaults, units, restrictions and environment variables.
---

# Command line

```text
wperfk [options] <url> [-- script arguments]
wperfk merge [--json] [--threshold E]... <hist files...>
wperfk merge --intervals <interval files...>
```

The URL is `http://`, `https://`, or for `--h2c` `http://`. With `--targets` it is optional. Arguments after `--` go to the Lua script's `init(args)`.

## Units

- **Numbers** take SI suffixes: `1k`, `1M`, `1G` (`-c 10k`).
- **Times** take a unit: `us`, `ms`, `s`, `m`, `h` (`-d 30s`, `-d 2m`). A bare number is seconds, except for `--busy-poll`, where it is microseconds. Options documented "whole seconds" accept only `s`, `m`, `h`.
- **Rates** (`-R`) are requests per second (`2000`, `5k`), or a count per period: `50/1s`, `3000/1m`, `5/100ms`. At least 1 req/s.

## Load

| Option | Default | Meaning |
|---|---|---|
| `-t, --threads <N>` | 2 | Threads. One per client core you can spare |
| `-c, --connections <N>` | 10 | Connections, in total, spread over the threads. Must be ≥ threads |
| `-d, --duration <T>` | 10s | Duration of the measured run (after `--warmup`) |
| `-R, --rate <R>` | none (closed loop) | Constant total rate: open loop, CO-corrected latency. Without it: closed loop, max throughput |
| `--stages <S>` | | Load shape in one run: `DUR:TARGET,...`, each a linear ramp from the previous target (0 first); `0s` is a step; a `c` suffix makes targets connections (closed loop). Replaces `-R` and `-d`; not with `--warmup`. See [Ramps and stages](../how-to/ramps-and-stages.md) |
| `-n, --requests <N>` | | Stop after exactly N responses. Without `-d`, no time limit |
| `--warmup <T>` | 0 | Send traffic for T first, excluded from every result (counters, histograms, Prometheus). Errors during it count towards `--bailout` |
| `--bailout <N>` | | Stop after N errors, exit code 2 |
| `-p, --pipeline <N>` | 1 | HTTP/1.1: N requests per connection written in one go, for every request source. HTTP/2 and HTTP/3: up to N concurrent streams per connection |
| `--busy-poll <T>` | off | Poll for up to T (`20us`; bare number µs; at most `10ms`) before the event loop sleeps, never past the next timer. Costs client CPU; for [same-host benchmarks](../how-to/same-host-benchmarks.md) |
| `--timeout <T>` | 2s | A request in flight with no response after T counts as a timeout. Whole seconds |

## Requests

| Option | Meaning |
|---|---|
| `-m, --method <M>` | HTTP method (default `GET`) |
| `-H, --header <H>` | Add a header, `"Name: value"`. Repeatable |
| `--body <S>` | Request body |
| `--body-file <F>` | Request body from a file (binary-safe) |
| `-s, --script <F>` | Lua script ([Lua API](lua-api.md)). `-m`, `-H` and `--body` set defaults the script can override |
| `--targets <F>` | Requests from a vegeta-format targets file or a HAR file, sent round-robin, with statistics per target ([format](targets-format.md)). Not with a script that defines `request()` |

## Protocol and connection

| Option | Meaning |
|---|---|
| `--http2` | HTTP/2 over TLS, ALPN `h2` (`https://` URLs). No fallback: a server that does not select `h2` stops the run (exit 1) |
| `--h2c` | Cleartext HTTP/2 with prior knowledge (`http://` URLs, also over `--unix-socket`) |
| `--http3` | HTTP/3 over QUIC (`https://` URLs; not with `--h2c` or `--unix-socket`). Only in builds with HTTP/3 (`wperfk -v`) |
| `--no-keepalive` | A new connection for every request; sends `Connection: close` unless you set `Connection`. Not with `-p` |
| `--source-ip <IPs>` | Bind new connections to these local addresses, round-robin, comma-separated (up to 64). Not with `--unix-socket` |
| `--resolve <H:P:A>` | Connect to address A for host H port P, keeping H for `Host`, SNI and verification (curl syntax). Repeatable, up to 16 |
| `--unix-socket <P>` | Connect to a Unix domain socket; the URL still sets `Host`, path and scheme |

## TLS

| Option | Meaning |
|---|---|
| `--verify` | Verify the server certificate and host name (off by default, as in wrk). System trust store, or the Windows certificate store |
| `--cacert <F>` | CA bundle for verification; implies `--verify` |
| `--cert <F>`, `--key <F>` | Client certificate and key (PEM), for mutual TLS |
| `--sni <S>` | TLS server name for SNI and verification (default: the URL's host) |

## Checks and stopping

| Option | Meaning |
|---|---|
| `--expect-status <L>` | Allowed status codes: `200,204`, `2xx,304`. Others are mismatches (exit 3) |
| `--expect-body <S>` | The response body must contain S. Others are mismatches (exit 3) |
| `--threshold <E>` | Pass/fail criterion, repeatable or comma-separated; any failure gives exit 4 ([Thresholds](thresholds.md)) |

## Output

| Option | Meaning |
|---|---|
| `-L, --latency` | Print the latency percentiles and the full spectrum, connect/TLS timing, and the per-target table |
| `-U, --u_latency` | Also print the uncorrected latency (implies `-L`) |
| `-B, --batch_latency` | With `-p`, measure the latency of whole batches instead of each request |
| `--status-codes` | Print the number of responses per status code |
| `--json` | One JSON object on stdout ([JSON output](json-output.md)); everything else, Lua `print` included, goes to stderr |
| `--progress <T>` | A progress line on stderr every T |
| `--interval-out <F>` | One JSON line per interval to F (`-` for stderr) ([format](interval-format.md)) |
| `--interval <T>` | Interval length for `--interval-out`: default `1s`, at least `100ms` |
| `--hist-out <F>` | Save totals and histograms for `wperfk merge` ([format](hist-format.md)) |
| `--prometheus <[H:]P>` | Serve live metrics at `/metrics` (default host 127.0.0.1) ([metrics](prometheus.md)) |
| `-v, --version` | Print the version, the event loop backend and the protocols, and exit |

## Restrictions

wperfk rejects these combinations at start-up with exit code 1 and a message:

| Combination | Why |
|---|---|
| `-c` < `-t` | Each thread needs a connection |
| `--stages` with `-R`, `-d` or `--warmup` | The plan sets rate and duration; start with a `0s` stage, or add a first stage |
| Rate and connection targets in one `--stages` | One plan, one unit |
| `--threshold` on `achieved` or `lag` without `-R` (or rate `--stages`) | A closed loop has no schedule |
| `--no-keepalive` with `-p` | A batch needs a connection that stays open |
| `--interval` without `--interval-out` | Nothing to apply it to |
| `--source-ip` with `--unix-socket` | No IP connection to bind |
| `--http3` with an `http://` URL, `--h2c` or `--unix-socket` | QUIC is TLS over UDP |
| `--h2c` with an `https://` URL | Use `--http2` |
| `--targets` with a script that defines `request()` | wperfk serves the targets |

## merge

```text
wperfk merge [--json] [--threshold E]... FILE...    # --hist-out files
wperfk merge --intervals FILE...                    # --interval-out files
```

The first form adds the histograms and totals of several `--hist-out` files and prints a report (or `--json`) of the same shape as a run's, with `stopped_by: "merged"`; thresholds and exit codes work as in a run. The second adds `--interval-out` lines with the same `interval` index and writes lines of the same format to stdout. See [Distributed runs](../how-to/distributed-runs.md).

## Environment

| Variable | Effect |
|---|---|
| `WPERFK_NO_EPOLL_PWAIT2=1` | Linux: use the millisecond timer path (wait to the last ms, then poll) instead of `epoll_pwait2`. For testing |
| `SSL_CERT_FILE`, `SSL_CERT_DIR` | OpenSSL's: the trust store for `--verify` without `--cacert`. Unset, wperfk (outside Windows) also looks for the usual bundles: `/etc/ssl/certs/ca-certificates.crt`, `/etc/pki/tls/certs/ca-bundle.crt`, `/etc/ssl/ca-bundle.pem`, `/etc/ssl/cert.pem`, `/usr/local/share/certs/ca-root-nss.crt` |
