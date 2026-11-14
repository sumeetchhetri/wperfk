---
title: HTTP/1.1 pipelining
sidebar_position: 10
description: Send several HTTP/1.1 requests per connection at once with -p, from any request source, and know what it measures.
---

# HTTP/1.1 pipelining

```bash
wperfk -t4 -c64 -p 16 -d30s http://127.0.0.1:8080/plaintext
```

`-p 16` writes 16 requests on each connection in one go, then waits for the 16 responses before writing the next batch. It works with every request source:

| Source | A batch is |
|---|---|
| Static request (URL, `-m`, `-H`, `--body`) | The request, 16 times |
| `--targets` file | 16 consecutive targets |
| Lua `request()` | 16 calls to `request()` |
| Lua `request()` that returns several requests in one string | The script's own batch (`-p` is ignored, with a warning) |

## What it measures

Pipelining removes the round trip between requests: the server reads many requests per system call and can answer them in one write. Benchmarks such as TechEmpower's plaintext test use it to measure a server's raw request handling. Most real clients (browsers, HTTP client libraries) do not pipeline, so pipelined throughput is an upper bound, not a forecast.

Latency is per request: each response's latency runs from the batch's send (or, in rate mode, from its schedule when the connection was still busy). `-B` measures whole batches instead: one latency per batch, from its send to its last response.

## In rate mode

```bash
wperfk -t4 -c32 -p 8 -d1m -R 50000 http://127.0.0.1:8080/
```

Batches are scheduled like single requests: each batch is due when its first request is. A connection carries `-p` requests at a time, so it needs fewer connections for the same rate. The `Rate:` warning takes `-p` into account when it suggests a `-c`.

## Restrictions

- Not with `--no-keepalive`: a batch needs a connection that stays open.
- For HTTP/2 and HTTP/3, `-p` means concurrent streams instead: requests are independent and answered in any order ([HTTP/2 and HTTP/3](http2-and-http3.md)).
- A server that does not support pipelining answers the first request and closes the connection, or answers them all slowly. That shows up as reconnects, read errors or low throughput, and is worth knowing before a proxy in front of it starts pipelining.
