---
title: Many requests without a script
sidebar_position: 7
description: Send a mix of requests from a vegeta-style targets file or a browser HAR file, and get statistics per request.
---

# Many requests without a script

A targets file lists requests; wperfk sends them round-robin, keeps statistics for each, and needs no Lua.

## A targets file

```text
# targets.txt: vegeta's HTTP format
GET https://api.example.com/users
Authorization: Bearer abc

GET https://api.example.com/users/42

POST https://api.example.com/orders
Content-Type: application/json
@order.json
```

```bash
wperfk -t2 -c20 -d1m -R 1000 --targets targets.txt --latency
```

- One target per block: a `METHOD URL` line, then any `Header: value` lines, then an optional `@file` line whose contents are the body. Blocks are separated by blank lines; lines starting with `#` are comments.
- `@file` paths are relative to the directory you run wperfk in.
- `-H` headers and `--body` apply to every target that does not set its own.
- The URL argument is optional with `--targets`; if you give it, it sets the primary origin (its `Host` header and TLS name), which matters with [several origins](multiple-origins.md).
- Targets may use any origins, http and https mixed.

The full grammar is in [Targets file format](../reference/targets-format.md).

## Order and pipelining

Each thread sends the targets in file order, round-robin: with three targets, the requests go 1, 2, 3, 1, 2, 3… on each thread. In rate mode every target is therefore sent about equally often. To weight a target, repeat its block. With `-p N`, a batch is N consecutive targets.

wperfk serves targets from C, without calling Lua per request: a targets run costs about as much CPU as a single static request. A script can still define `init()`, `response()` and `done()`, but not `request()`.

## A HAR file

Save a browser session from the developer tools ("Save all as HAR") and use it directly:

```bash
wperfk -t2 -c20 -d1m -R 200 --targets session.har --latency
```

wperfk detects a HAR file by its content (it starts with `{`). Every http(s) request in it becomes a target, with its method, URL, headers and body. Pseudo-headers (`:authority`) and connection-specific headers (`Host`, `Content-Length`, `Connection`, `Transfer-Encoding`, `Keep-Alive`) are dropped: wperfk sets its own. Other entries (`wss://`, `data:`) are skipped, with a count on stderr.

A HAR replays a session's requests as a mix, not as a sequence of user journeys: wperfk sends them round-robin on every connection, with the headers recorded (cookies and tokens included, which may have expired). For journeys with state, use a [Lua script](lua-scripts.md) or [GATF](../GATF.md).

## Per-target statistics

With `--latency`, the report adds a table per target (the first 50; all of them are in `--json`):

```text
Targets (latency corrected):
     #  Method  URL                                           Requests    Errors       p50       p99       max
     1  GET     http://127.0.0.1:8080/users                       3324         0   65.00us  156.00us    2.26ms
     2  GET     http://127.0.0.1:8080/orders                      3323         0   67.00us  160.00us    0.87ms
     3  POST    http://127.0.0.1:8080/orders                      3322         0   70.00us  157.00us    2.27ms
```

`--json` has `targets`: one object per target, in file order, with `method`, `url`, `requests`, `errors` (`total`, `read`, `write`, `timeout`, `status`, `mismatch`) and `latency` (corrected in rate mode). Every response is attributed to the target whose request it answers; connect errors belong to no target.

Per-target histograms have 1% resolution and cost about 31 KB per target per thread. They are kept only with `--json` or `--latency`, and capped at 256 MB in total: later targets then report `"latency": null`, with a warning. Thresholds stay global, and per-target statistics are not carried through `--hist-out` and `merge`.
