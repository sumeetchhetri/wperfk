---
title: Protocols
sidebar_position: 6
description: HTTP/1.1 with pipelining, HTTP/2 (TLS and h2c) with concurrent streams, and HTTP/3 over QUIC, and what changes between them.
---

# Protocols

wperfk speaks HTTP/1.1 by default, HTTP/2 with `--http2` (TLS) or `--h2c` (cleartext), and HTTP/3 with `--http3`. Whatever the protocol, requests come from the same sources (a static request, a Lua `request()`, a `--targets` file), and latency, correction, errors and thresholds work the same way. `--json` reports the protocol used as `protocol`: `http/1.1`, `h2`, `h2c` or `h3`.

## HTTP/1.1 and pipelining

One request at a time per connection, unless you pipeline. `-p N` writes N requests in one go on each connection and waits for all N responses before the next batch. It works with every request source: a static request is repeated N times, a `--targets` file contributes N consecutive targets per batch, and a Lua `request()` is called N times per batch. (A `request()` that already returns several requests, like `scripts/pipeline.lua`, keeps its own batch, and `-p` is ignored with a warning.)

Pipelining raises throughput when the server or the network round trip, not the server's work, is the limit. Latency is measured per request; `-B` measures whole batches instead. Not every server handles pipelining well, which is itself worth knowing before a proxy in front of it starts pipelining.

## HTTP/2

```bash
wperfk --http2 -c16 -p 32 -d30s https://api.example.com/      # TLS, ALPN h2
wperfk --h2c   -c16 -p 32 -d30s http://127.0.0.1:8080/        # cleartext, prior knowledge
```

One nghttp2 session per connection. `-p N` means up to N concurrent **streams** per connection (default 1), capped by the server's `SETTINGS_MAX_CONCURRENT_STREAMS` (one stream until the server's settings arrive). Every stream is one request with its own latency, status and expectations. In rate mode a connection's *k*-th request is due at *k*/rate as for HTTP/1.1, and correction applies per stream: a stream starts at its scheduled time when all of the connection's streams were busy then.

- `--http2` needs an `https://` URL and negotiates `h2` with ALPN. A server that does not select `h2` stops the run with exit code 1: wperfk never silently falls back to HTTP/1.1.
- `--h2c` speaks cleartext HTTP/2 with prior knowledge, to `http://` URLs, including over `--unix-socket`.
- Requests are written as HTTP/1.1 text (by you, a script, or a targets file) and converted: `Host` becomes `:authority`, header names are lowercased, and the connection-specific headers HTTP/2 forbids are dropped (`Connection`, `Keep-Alive`, `Proxy-Connection`, `Transfer-Encoding`, `Upgrade`, `HTTP2-Settings`, and `TE` other than `TE: trailers`). Upgrade and `CONNECT` requests are rejected.
- Lua `response()` gets lowercase header names, trailers included (so a gRPC script can check `grpc-status`).
- A stream the server resets counts in `errors.reset`. `GOAWAY` is a reconnect, as described in [Connections](connections.md#keep-alive-and-reconnects). `--no-keepalive` sends one request per connection. `-B` has no effect.
- `bytes` counts HTTP/2 frames as read (after TLS).

## HTTP/3

```bash
wperfk --http3 -c16 -p 32 -d30s https://edge.example.com/
```

QUIC by ngtcp2 with TLS from OpenSSL 3.5 or later, and HTTP/3 by nghttp3: one connected UDP socket per connection, in the same event loop as everything else. Everything in the HTTP/2 section applies (streams, conversion, `response()`, `errors.reset`, `GOAWAY`), with these differences:

- `-p N` is capped by the streams the server allows (`MAX_STREAMS`).
- `connect` and `tls` both record the QUIC handshake, which is one exchange. A handshake that fails or takes more than 10 seconds is a connect error, as is a server that does not accept `h3`.
- A clean close by the server, or its idle timeout with nothing in flight, is a reconnect.
- `bytes` counts UDP payloads (QUIC packets).
- No 0-RTT, connection migration or ECN; packets are at most 1452 bytes.
- `--http3` needs an `https://` URL, and cannot be combined with `--h2c` or `--unix-socket`.

HTTP/3 is built in when the OpenSSL found at build time is 3.5 or later: every release binary except FreeBSD's has it. `wperfk -v` lists the protocols a binary speaks; without HTTP/3, `--http3` exits with code 1.

Per request, HTTP/3 costs the client more CPU than HTTP/2 (about 1.7× in wperfk's own measurements): encryption and one system call per packet, and more wakeups per request. Plan for fewer requests per client core.

## Which protocol to test

Test the protocol your users' traffic arrives with at the hop you are measuring. Behind a CDN or a load balancer that terminates HTTP/2 or HTTP/3, the origin often still speaks HTTP/1.1: test the edge with the edge's protocol, and the origin with the origin's.
