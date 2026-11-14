---
title: Troubleshooting and FAQ
sidebar_position: 6
description: Common errors and surprising results, with their causes and fixes.
---

# Troubleshooting and FAQ

## Errors at start-up

**`unable to connect to HOST:PORT Connection refused`**: nothing is listening at that address. wperfk tries one connection before starting, so a wrong port fails at once instead of producing a run of connect errors. Check the URL, and `--resolve` or `--unix-socket` if you use them.

**`number of connections must be >= threads`**: `-c` is divided over `-t` threads; each needs at least one. Lower `-t` or raise `-c`.

**`HOST did not select HTTP/2 (ALPN h2); omit --http2 to test HTTP/1.1`**: the server did not negotiate `h2`, and the run stops with exit code 1. wperfk never falls back to HTTP/1.1, so you always know which protocol you measured. Use `--h2c` for cleartext HTTP/2, or drop `--http2`.

**`--http3 needs an https:// URL, and no --h2c or --unix-socket`**, or `--http3` exits 1 on a binary that lacks it: `wperfk -v` lists the protocols. Builds against an OpenSSL older than 3.5 have no HTTP/3.

**`--stages sets the rate: drop -R`** (also `-d`, `--warmup`): a stage plan replaces those options. Start with a `0s` stage to begin at a rate, or add a first stage instead of a warm-up.

**`--targets cannot be combined with a script that defines request()`**: wperfk serves the targets itself. Keep the script's `init`, `response` or `done`, and drop its `request`.

**`--no-keepalive cannot be combined with -p`**: a pipelined batch needs a connection that stays open.

**`--threshold on achieved or lag needs -R (or rate --stages)`**: closed loops have no schedule to fall behind.

## Surprising numbers

**The rate isn't reached and `rate_limited_by` is `connections`.** Each connection carries one request (or one `-p` batch) at a time. At the measured response time, `-c` connections can't carry `-R`. Use the `-c` the warning suggests, or more.

**The rate isn't reached and `rate_limited_by` is `unknown`.** The server, or the client's CPU, could not keep up. Check the client machine's CPU while the test runs. If it is saturated, add threads (up to its cores) or [more machines](../how-to/distributed-runs.md). If not, the server is the limit, and the latency shows what users would see.

**A plain `-R` run reports fewer requests in its latency than it sent.** That is wrk2's 10-second calibration: latency histograms restart about 10 s in. Use `--stages` for long constant-rate runs, or `--warmup` ([details](concepts/scheduling.md#calibration)).

**A short `-R` run with many connections reaches only part of the rate.** With plain `-R`, each thread opens its connections 5 ms apart, so 1000 connections on one thread take 5 s to open. Use more threads, a longer run, `--warmup`, or `--stages`.

**Closed-loop latency looks great, rate-mode latency doesn't.** That is [coordinated omission](concepts/coordinated-omission.md): the closed loop waited out the server's stalls without measuring them. The rate-mode number is the one users see.

**wperfk reports lower latency than wrk2 at the same rate.** wrk2 rounds its send timers to whole milliseconds and counts its own lateness as latency, so its floor is about 1 ms. wperfk sends to about 0.1 ms and reports its own lateness separately.

**oha (or another tool) gets more req/s from the same server on the same machine.** On one host, a client that sleeps between responses makes the server pay for waking it. A cheaper client sleeps more. `--busy-poll 20us` removes that cost ([same-host benchmarks](../how-to/same-host-benchmarks.md)). Over a real network this does not apply.

**Timeouts keep counting up for a server that hangs.** Timeouts are checked every 2 s, and a request still in flight past `--timeout` counts once per check; the connection is not closed, as in wrk.

**Errors include `read` errors when the server restarts or a load balancer drains.** A connection reset mid-request is a read error. A server that closes an *idle* connection is a reconnect, not an error.

## Platform notes

**Too many open files.** Each connection is a file descriptor: `ulimit -n 65536` before large runs.

**Connect errors past about 28k–64k connections to one server.** The client ran out of ephemeral ports. Use `--source-ip` with several local addresses ([many connections](../how-to/many-connections.md)).

**Windows: lower throughput than Linux on the same hardware.** Expected: the event loop goes through wepoll (the same AFD interface libuv uses). Widen the ephemeral port range for many connections: `netsh int ipv4 set dynamicport tcp start=10000 num=55535`.

**Windows: output has CRLF line endings,** `--json` included. It is still valid JSON.

**Windows: named pipes.** Not supported. `--unix-socket` uses AF_UNIX, available from Windows 10 1803.

**riscv64.** Not supported yet: LuaJIT has no riscv64 port. A PUC Lua 5.1 build is planned; scripts that use `ffi` won't run on it.

## Still stuck

Run with `--latency --status-codes` and, for scripts, print from `response()`. With `--json`, Lua `print` goes to stderr, so it never corrupts the JSON. Then [open an issue](https://github.com/sumeetchhetri/wperfk/issues) with the command line, `wperfk -v`, and the output.
