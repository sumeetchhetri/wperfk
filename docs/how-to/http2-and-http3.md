---
title: HTTP/2 and HTTP/3
sidebar_position: 11
description: Load-test HTTP/2 (TLS or h2c) and HTTP/3 endpoints with concurrent streams, and what changes in the results.
---

# HTTP/2 and HTTP/3

## HTTP/2 over TLS

```bash
wperfk --http2 -t4 -c16 -p 64 -d1m -R 20000 --latency https://api.example.com/v1/items
```

- `--http2` needs an `https://` URL and negotiates `h2` with ALPN. A server that does not select it stops the run (exit code 1) rather than silently testing HTTP/1.1.
- `-p 64` keeps up to 64 streams in flight per connection, fewer if the server's `SETTINGS_MAX_CONCURRENT_STREAMS` is lower. Without `-p`, one stream per connection.
- Fewer connections with more streams is how real HTTP/2 clients behave (browsers use one connection per origin). Choose `-c × -p` to carry the rate: each stream holds one request.

## Cleartext HTTP/2 (h2c)

```bash
wperfk --h2c -t2 -c8 -p 32 -d30s http://127.0.0.1:8080/
wperfk --h2c -t2 -c8 -p 32 -d30s --unix-socket /run/app.sock http://localhost/
```

Prior knowledge: wperfk speaks HTTP/2 from the first byte, with no upgrade. Typical for service meshes, gRPC without TLS, and backends behind a TLS-terminating proxy.

## HTTP/3

```bash
wperfk --http3 -t4 -c16 -p 32 -d1m -R 10000 --latency https://edge.example.com/
```

- QUIC over UDP, `https://` URLs only, not with `--unix-socket`. The binary must have HTTP/3: check with `wperfk -v` (every release binary except FreeBSD's does).
- `connect` and `tls` both record the QUIC handshake. A handshake that fails or takes longer than 10 s, or a server that does not accept `h3`, is a connect error.
- The client spends more CPU per request than with HTTP/2 (about 1.7×): plan for fewer requests per client core, and watch the client's CPU.
- Firewalls often block UDP 443 where TCP 443 is open. If every connection fails, check that path first.

## Requests

Write requests as HTTP/1.1, whatever the protocol: a static request, a targets file or `wrk.format()` in Lua. wperfk converts them: `Host` becomes `:authority`, header names are lowercased, and headers HTTP/2 forbids (`Connection`, `Keep-Alive`, `Proxy-Connection`, `Transfer-Encoding`, `Upgrade`, `HTTP2-Settings`, `TE` other than `TE: trailers`) are dropped. Upgrade and `CONNECT` requests are rejected at start-up.

Lua `response()` receives lowercase header names, trailers included.

## What changes in the results

- `protocol` in `--json`: `h2`, `h2c` or `h3`.
- Latency and correction are per stream: in rate mode a stream starts at its scheduled time when all of the connection's streams were busy then.
- `errors.reset` counts streams the server reset (`RST_STREAM`), for example when it refuses streams under load.
- `GOAWAY` finishes the streams the server accepted, then reconnects: a reconnect, not an error. Streams above its last stream id are sent again. A `GOAWAY` with an error code also counts a read error.
- `bytes` counts HTTP/2 frames (after TLS), or UDP payloads for HTTP/3.
- `-B` has no effect: streams have no batches.

For gRPC over HTTP/2, see [gRPC](grpc.md). The protocol details are in [Protocols](../guide/concepts/protocols.md).
