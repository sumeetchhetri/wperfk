---
title: Connections
sidebar_position: 5
description: Threads and connections, keep-alive and reconnects, timeouts, errors, and the limits of one client machine.
---

# Connections

## Threads and connections

`-t N` starts N threads, each with its own event loop (epoll, kqueue or wepoll) and its own Lua state. `-c N` is the total number of connections, divided evenly over the threads, so `-c` must be at least `-t`. Each thread runs its connections independently: there are no locks on the request path, and results are combined at the end.

- **Threads**: one per client core you can spare. More threads than cores adds context switches, not load.
- **Connections**: in a closed loop, the concurrency you want to test. In rate mode, enough to carry the rate: each connection has one request (or one `-p` batch) in flight, so at least `rate × response time`, with headroom for slow responses. The [Rate line](../reading-the-report.md#rate-rate-mode-and-rate-stages) tells you when it was too few.

## Keep-alive and reconnects

Connections are kept open and reused, as browsers and API clients do. A connection is replaced when:

- the server closes it: `Connection: close`, or its idle timeout while nothing was in flight. wperfk reconnects and counts a **reconnect**, not an error;
- `--no-keepalive` is set: every request opens a new connection and sends `Connection: close` (unless you set a `Connection` header yourself). This measures connection setup as much as the request, which is the point when you test a TLS terminator or a server's accept path. It cannot be combined with `-p`;
- an HTTP/2 or HTTP/3 server sends `GOAWAY`: the streams it accepted finish, then the connection reconnects. Streams above its last stream id are sent again. A `GOAWAY` with an error code also counts a read error;
- an error occurs (below): the connection is closed and opened again.

`reconnects`, `connections_opened` and `tls_handshakes` in `--json` count these; with `--latency` (or `--no-keepalive`) the report adds `Connect:` and `TLS:` lines with connect and handshake time percentiles.

In rate mode with plain `-R`, each thread opens its connections 5 ms apart (as wrk2 does). With many connections per thread that takes a while: 1000 connections on one thread take 5 seconds to open, and a short run reaches only part of the rate until they are. Use more threads, a longer run, `--warmup`, or `--stages` (which opens all connections at once and spreads the requests instead).

## Errors

| Error | Counted when | JSON |
|---|---|---|
| connect | A connection could not be opened (refused, unreachable, TLS or QUIC handshake failed) | `errors.connect` |
| read | Reading a response failed (reset by the peer, TLS error, malformed response) | `errors.read` |
| write | Writing a request failed | `errors.write` |
| timeout | A request in flight got no response within `--timeout` (default 2 s) | `errors.timeout` |
| status | A response had status 400 or above | `errors.status` |
| mismatch | A response failed `--expect-status` or `--expect-body` | `errors.mismatch` |
| reset | An HTTP/2 or HTTP/3 server reset a stream (`RST_STREAM`) | `errors.reset` |

`errors.total` is their sum. Timeouts are checked every 2 seconds, as in wrk: a request still in flight past `--timeout` counts once per check, and its connection is left open, so a server that never answers shows a growing timeout count rather than a reconnect loop. Idle connections never time out. `--bailout N` stops the run after N errors with exit code 2; errors during `--warmup` count towards it.

## Limits of one client machine

At high connection counts the client machine runs out of something before the server does:

- **File descriptors**: one per connection. Raise the limit (`ulimit -n 65536`) before going past about a thousand connections.
- **Ephemeral ports**: each connection to the same server address and port needs its own local port, about 28k–64k per local address depending on the OS. `--source-ip 10.0.0.2,10.0.0.3` spreads connections over several local addresses; on Linux `IP_BIND_ADDRESS_NO_PORT` lets each address carry more than 64k. On Windows, widen the range: `netsh int ipv4 set dynamicport tcp start=10000 num=55535`.
- **CPU**: when `rate_limited_by` is `unknown` and the client's cores are busy, the client is the bottleneck. Use more threads or more machines ([distributed runs](../../how-to/distributed-runs.md)).

[Many connections](../../how-to/many-connections.md) is the step-by-step version.
